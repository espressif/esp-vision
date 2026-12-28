/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "codec_backend.h"
#include "driver/jpeg_decode.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_private/esp_cache_private.h"
#include "esp_private/dma2d.h"
#include "hal/dma2d_ll.h"
#include "soc/dma2d_channel.h"
#include <stdatomic.h>
#include <string.h>

// IDF 5.5 and 6.x set up the JPEG RX color matrix before registering
// callbacks, then start DMA. P4 and S31 have one RX channel for this job.
_Static_assert(DMA2D_LL_RX_CHANNEL_SUPPORT_RO_MASK == 1 &&
               DMA2D_LL_RX_CHANNEL_SUPPORT_CSC_MASK == 1, "Expected JPEG RX on DMA2D channel zero");
_Static_assert(ATOMIC_POINTER_LOCK_FREE == 2, "DMA callbacks require lock-free pointers");

// imlib serializes our decodes. The DMA scheduler may pick the job in an ISR
// on the other core. Match IDF's callback context, never the submitting task.
static DRAM_ATTR _Atomic(void *) full_range_engine;

static inline __attribute__((always_inline)) void jpeg_matrix_row(volatile dma2d_color_param_reg_t *row,
                                                                  int cb, int cr)
{
    // Full-range JPEG YCbCr, Q8. Center Cb and Cr at 128 before RGB565 packing.
    dma2d_color_param_reg_t coeff = {.a = 256, .b = cb, .c = cr, .d = -128 * (cb + cr)};
    row->val[0] = coeff.val[0];
    row->val[1] = coeff.val[1];
}

esp_err_t __real_dma2d_register_rx_event_callbacks(dma2d_channel_handle_t channel,
                                                   dma2d_rx_event_callbacks_t *callbacks, void *user);

esp_err_t IRAM_ATTR __wrap_dma2d_register_rx_event_callbacks(dma2d_channel_handle_t channel,
                                                             dma2d_rx_event_callbacks_t *callbacks, void *user)
{
    const esp_err_t status = __real_dma2d_register_rx_event_callbacks(channel, callbacks, user);
    if (status == ESP_OK && user && user == atomic_load(&full_range_engine)) {
        dma2d_dev_t *dev = DMA2D_LL_GET_HW(0);
        if (dev->in_channel[0].in_peri_sel.in_peri_sel_chn == SOC_DMA2D_TRIG_PERIPH_JPEG_RX &&
                dev->in_channel[0].in_color_convert.in_color_3b_proc_en_chn &&
                !dev->in_channel[0].in_color_convert.in_color_output_sel_chn) {
            volatile dma2d_color_param_group_chn_reg_t *matrix = &dev->in_channel[0].in_color_param_group;
            jpeg_matrix_row(&matrix->param_h, 0, 359);
            jpeg_matrix_row(&matrix->param_m, -88, -183);
            jpeg_matrix_row(&matrix->param_l, 454, 0);
            atomic_store(&full_range_engine, NULL);
        }
    }
    return status;
}

#define JPEG_DMA_MAX_DIMENSION ((1U << 14) - 1)
#define JPEG_DMA_MAX_STREAM ((1U << 28) - 1)
#define JPEG_DMA_ALIGNMENT 16

/* Restrict hardware decoding to a single interleaved baseline scan, with
 * canonical YCbCr component ordering for RGB output. The common validator
 * has already checked segment bounds, table references and final EOI. */
static bool jpeg_sampling(esp_vision_libs_bytes_view_t encoded, bool color, uint8_t *sampling)
{
    const uint8_t *p = encoded.data + 2;
    const uint8_t *end = encoded.data + encoded.size_bytes;
    const uint8_t *frame = NULL;
    unsigned quantizers = 0;
    const unsigned components = color ? 3 : 1;
    while (p < end && *p++ == 0xff) {
        while (p < end && *p == 0xff) {
            ++p;
        }
        if (end - p < 3) {
            return false;
        }
        const uint8_t marker = *p++;
        const size_t length = (size_t)p[0] << 8 | p[1];
        if (length < 2 || length > (size_t)(end - p)) {
            return false;
        }
        const uint8_t *segment = p + 2;
        p += length;
        if (marker == 0xdb) {
            // IDF programs quantizers from slot zero up to the table count.
            // Avoid sparse or redefined tables and non-baseline precision.
            for (const uint8_t *q = segment; q < p; q += 65) {
                if (p - q < 65 || *q > 3 || (quantizers & (1U << *q))) {
                    return false;
                }
                quantizers |= 1U << *q;
            }
        } else if (marker == 0xc0) {
            if (length != 8 + 3 * components || segment[5] != components) {
                return false;
            }
            frame = segment + 6;
            *sampling = frame[1];
            if (color ? ((*sampling != 0x11 && *sampling != 0x21 && *sampling != 0x22) ||
                         frame[0] != 1 || frame[3] != 2 || frame[6] != 3 || frame[4] != 0x11 || frame[7] != 0x11) :
                    (*sampling != 0x11)) {
                return false;
            }
        } else if (marker == 0xee || marker == 0xdd) {
            return false;
        } else if (marker == 0xda) {
            if (!frame || (quantizers & (quantizers + 1)) ||
                    length != 6 + 2 * components || segment[0] != components) {
                return false;
            }
            for (unsigned i = 0; i < components; ++i) {
                const uint8_t tables = segment[2 + i * 2];
                if (segment[1 + i * 2] != frame[i * 3] || (tables >> 4) > 1 || (tables & 15) > 1) {
                    return false;
                }
            }
            while ((p = memchr(p, 0xff, (size_t)(end - p))) != NULL) {
                ++p;
                while (p < end && *p == 0xff) {
                    ++p;
                }
                if (p == end) {
                    return false;
                }
                if (*p) {
                    return *p == 0xd9 && p + 1 == end;
                }
                ++p;
            }
            return false;
        }
    }
    return false;
}

static bool psram_dma_span(const void *data, size_t size)
{
    return esp_ptr_dma_ext_capable(data) && esp_ptr_dma_ext_capable((const uint8_t *)data + size - 1);
}

void *evl_hw_jpeg_decode(esp_vision_libs_context_t context, esp_vision_libs_bytes_view_t encoded,
                         const esp_vision_libs_encoded_info_t *info)
{
    const bool color = info->decoded_format == ESP_VISION_LIBS_RGB565_LE;
    uint8_t sampling = 0;
    if (info->width > JPEG_DMA_MAX_DIMENSION || info->height > JPEG_DMA_MAX_DIMENSION ||
            encoded.size_bytes > JPEG_DMA_MAX_STREAM || !jpeg_sampling(encoded, color, &sampling) ||
            info->width % (8U * (sampling >> 4)) || info->height % (8U * (sampling & 15))) {
        return NULL;
    }

    // Give IDF exclusive cache lines. The decoder synchronizes both spans.
    // Never submit caller output: even a timed-out job may write partial rows.
    const size_t bytes = (size_t)info->width * info->height * (color ? 2 : 1);
    void *pixels = NULL;
    // P4 and S31 use different data cache line sizes.
    size_t alignment = 0;
    if (esp_cache_get_alignment(MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA, &alignment) != ESP_OK ||
            alignment < JPEG_DMA_ALIGNMENT || bytes % alignment ||
            evl_workspace_alloc(context, EVL_POOL_PSRAM, bytes, alignment, &pixels) != ESP_VISION_LIBS_OK ||
            !psram_dma_span(pixels, bytes)) {
        return NULL;
    }

    // An unaligned slice or flash-resident JPEG can borrow the unused
    // software decoder scratch. Never increase the caller's workspace budget.
    if ((uintptr_t)encoded.data % JPEG_DMA_ALIGNMENT || !psram_dma_span(encoded.data, encoded.size_bytes)) {
        void *copy = NULL;
        if (evl_workspace_alloc(context, EVL_POOL_PSRAM, encoded.size_bytes, JPEG_DMA_ALIGNMENT, &copy) != ESP_VISION_LIBS_OK ||
                !psram_dma_span(copy, encoded.size_bytes)) {
            return NULL;
        }
        memcpy(copy, encoded.data, encoded.size_bytes);
        encoded.data = copy;
    }

    const jpeg_decode_cfg_t cfg = {
        .output_format = color ? JPEG_DECODE_OUT_FORMAT_RGB565 : JPEG_DECODE_OUT_FORMAT_GRAY,
        .rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR, // IDF's little-endian RGB565.
        .conv_std = JPEG_YUV_RGB_CONV_STD_BT601,
    };
    // A job owns its handle so format changes and failures cannot leak
    // decoder state into the next image. IDF allocates outside our workspace.
    const jpeg_decode_engine_cfg_t engine_cfg = {.timeout_ms = 200};
    jpeg_decoder_handle_t engine = NULL;
    evl_context_accounting_incomplete(context);
    if (jpeg_new_decoder_engine(&engine_cfg, &engine) != ESP_OK) {
        return NULL;
    }
    if (color) {
        atomic_store(&full_range_engine, engine);
    }
    uint32_t produced = 0;
    const esp_err_t status = jpeg_decoder_process(engine, &cfg, encoded.data, (uint32_t)encoded.size_bytes,
                                                  pixels, (uint32_t)bytes, &produced);
    // If the driver skipped the hook, discard uncorrected RGB and retry in software.
    const bool configured = !atomic_exchange(&full_range_engine, NULL);
    const esp_err_t released = jpeg_del_decoder_engine(engine);
    return configured && status == ESP_OK && released == ESP_OK && produced == bytes ? pixels : NULL;
}
