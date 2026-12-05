/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "decode_diagnostic.h"
#include "esp_dma_utils.h"
#include "esp_memory_utils.h"
#include <string.h>

#define JPEG_DMA_MAX_DIMENSION ((1U << 14) - 1)
#define JPEG_DMA_MAX_STREAM ((1U << 28) - 1)
#define JPEG_DMA_ALIGNMENT 16

/* Restrict the diagnostic to a single interleaved baseline scan, with
 * canonical YCbCr component ordering for RGB output. The common validator
 * has already checked segment bounds, table references and final EOI. */
static bool jpeg_sampling(esp_vision_libs_bytes_view_t encoded, bool color, uint8_t *sampling)
{
    const uint8_t *p = encoded.data + 2;
    const uint8_t *end = encoded.data + encoded.size_bytes;
    const uint8_t *frame = NULL;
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
        if (marker == 0xc0) {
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
            if (!frame || length != 6 + 2 * components || segment[0] != components) {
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

esp_vision_libs_status_t evl_jpeg_p4_decode_validated(
    jpeg_decoder_handle_t engine, esp_vision_libs_bytes_view_t encoded,
    const esp_vision_libs_encoded_info_t *info, esp_vision_libs_image_buffer_t *destination)
{
#if defined(CONFIG_SECURE_FLASH_ENC_ENABLED)
    /* The IDF hardware backend cannot decode from or into encrypted PSRAM. */
    return ESP_VISION_LIBS_UNSUPPORTED;
#endif
    const bool color = info->decoded_format == ESP_VISION_LIBS_RGB565_LE;
    const size_t row_bytes = (size_t)info->width * (color ? 2 : 1);
    if (info->decoded_format != destination->format || destination->stride_bytes != row_bytes ||
            info->width > JPEG_DMA_MAX_DIMENSION || info->height > JPEG_DMA_MAX_DIMENSION ||
            encoded.size_bytes > JPEG_DMA_MAX_STREAM || (uintptr_t)encoded.data % JPEG_DMA_ALIGNMENT) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }

    uint8_t sampling = 0;
    if (!jpeg_sampling(encoded, color, &sampling) ||
            info->width % (8U * (sampling >> 4)) || info->height % (8U * (sampling & 15))) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }

    /* With MCU-aligned dimensions the driver writes exactly this span.
     * Give it just that span, so cache invalidation stays within the image. */
    const size_t bytes = row_bytes * info->height;
    const esp_dma_mem_info_t dma = {.dma_alignment_bytes = JPEG_DMA_ALIGNMENT};
    if (!psram_dma_span(encoded.data, encoded.size_bytes) || !psram_dma_span(destination->data, bytes) ||
            !esp_dma_is_buffer_alignment_satisfied(destination->data, bytes, dma)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }

    const jpeg_decode_cfg_t cfg = {
        .output_format = color ? JPEG_DECODE_OUT_FORMAT_RGB565 : JPEG_DECODE_OUT_FORMAT_GRAY,
        .rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR, /* IDF's little-endian RGB565. */
        .conv_std = JPEG_YUV_RGB_CONV_STD_BT601,
    };
    uint32_t produced = 0;
    const esp_err_t status = jpeg_decoder_process(engine, &cfg, encoded.data, (uint32_t)encoded.size_bytes,
                                                  destination->data, (uint32_t)bytes, &produced);
    return status == ESP_OK && produced == bytes ? ESP_VISION_LIBS_OK : ESP_VISION_LIBS_BACKEND_ERROR;
}
