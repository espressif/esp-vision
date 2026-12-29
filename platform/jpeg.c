/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "jpeg.h"
#include "jpeg_validate.h"
#include "esp_vision_libs/image/codec.h"
#include "esp_vision_libs/image/transform.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "soc/soc_caps.h"

#include "camera.h"
#include "ev_memory.h"
#include "evl_jpeg_decode_workspace.h"

#ifndef SOC_JPEG_ENCODE_SUPPORTED
#define SOC_JPEG_ENCODE_SUPPORTED 0
#endif

#include "esp_heap_caps.h"
#include "esp_log.h"

#if defined(CONFIG_IDF_TARGET_ESP32S3) && __has_include("esp_jpeg_dec.h")
#include "esp_jpeg_dec.h"
#define ESP_VISION_S3_CAMERA_JPEG 1
#else
#define ESP_VISION_S3_CAMERA_JPEG 0
#endif

static esp_vision_libs_context_t s_decode_context;
static size_t s_decode_workspace;

// Only the foreground VM owns these workspaces. Never overwrite the separate
// preview cache, which may still have a consumer. Drop large one-off buffers.
static esp_vision_libs_bytes_buffer_t s_reuse_cpu;
#define ESP_VISION_JPEG_REUSE_CPU_LIMIT (128U * 1024U)

static esp_err_t jpeg_libs_error(esp_vision_libs_status_t status)
{
    switch (status) {
    case ESP_VISION_LIBS_OK: return ESP_OK;
    case ESP_VISION_LIBS_NO_MEMORY:
    case ESP_VISION_LIBS_BUFFER_TOO_SMALL: return ESP_ERR_NO_MEM;
    case ESP_VISION_LIBS_INVALID_ARGUMENT: return ESP_ERR_INVALID_ARG;
    case ESP_VISION_LIBS_UNSUPPORTED: return ESP_ERR_NOT_SUPPORTED;
    case ESP_VISION_LIBS_BUSY: return ESP_ERR_INVALID_STATE;
    default: return ESP_ERR_INVALID_RESPONSE;
    }
}

void esp_vision_jpeg_decode_deinit(void)
{
    if (esp_vision_camera_is_vm_task() && s_decode_context) {
        esp_vision_libs_status_t status = esp_vision_libs_context_destroy(&s_decode_context);
        if (status == ESP_VISION_LIBS_OK) {
            s_decode_workspace = 0;
        } else {
            ESP_LOGE("esp_vision_jpeg", "Decoder cleanup failed (%d)", (int)status);
        }
    }
}

static esp_err_t jpeg_decode_workspace(size_t bytes)
{
    if (s_decode_context && s_decode_workspace >= bytes) {
        return ESP_OK;
    }
    if (s_decode_context) {
        esp_vision_libs_status_t status = esp_vision_libs_context_destroy(&s_decode_context);
        if (status != ESP_VISION_LIBS_OK) {
            return jpeg_libs_error(status);
        }
        s_decode_workspace = 0;
    }
    esp_vision_libs_context_config_t config = {
        .workspace_psram_bytes = bytes,
        .persistent_psram_limit = heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
        .persistent_internal_limit = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        .total_peak_psram_limit = heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
        .total_peak_internal_limit = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        .allow_psram_fallback_to_internal = true,
    };
    esp_vision_libs_status_t status = esp_vision_libs_context_create(&config, &s_decode_context);
    if (status == ESP_VISION_LIBS_OK) {
        s_decode_workspace = bytes;
    }
    return jpeg_libs_error(status);
}

#if ESP_VISION_S3_CAMERA_JPEG
static esp_err_t s3_camera_jpeg_error(jpeg_error_t status)
{
    switch (status) {
    case JPEG_ERR_OK: return ESP_OK;
    case JPEG_ERR_NO_MEM: return ESP_ERR_NO_MEM;
    case JPEG_ERR_UNSUPPORT_FMT:
    case JPEG_ERR_UNSUPPORT_STD: return ESP_ERR_NOT_SUPPORTED;
    default: return ESP_ERR_INVALID_RESPONSE;
    }
}

static esp_err_t s3_camera_jpeg_decode(esp_vision_libs_bytes_view_t encoded,
                                       esp_vision_libs_image_buffer_t *dst)
{
    const bool gray = dst->format == ESP_VISION_LIBS_GRAY8;
    const size_t rgb_stride = dst->width * 2U;
    const size_t dst_stride = gray ? dst->width : rgb_stride;
    const bool direct = !gray && ((uintptr_t)dst->data & 15U) == 0;
    if ((dst->width & 7U) || (dst->height & 7U) || dst->stride_bytes != dst_stride ||
            dst->height > dst->capacity_bytes / dst_stride || encoded.size_bytes > INT_MAX) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
    config.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
    config.block_enable = !direct;
    jpeg_dec_handle_t decoder = NULL;
    esp_err_t result = s3_camera_jpeg_error(jpeg_dec_open(&config, &decoder));
    if (result != ESP_OK) {
        return result;
    }

    jpeg_dec_io_t io = {.inbuf = (uint8_t *)encoded.data, .inbuf_len = (int)encoded.size_bytes};
    jpeg_dec_header_info_t header = {0};
    int output_bytes = 0;
    void *block = NULL;
    result = s3_camera_jpeg_error(jpeg_dec_parse_header(decoder, &io, &header));
    if (result != ESP_OK) {
        goto done;
    }
    if (header.width != dst->width || header.height != dst->height) {
        result = ESP_ERR_INVALID_RESPONSE;
        goto done;
    }
    result = s3_camera_jpeg_error(jpeg_dec_get_outbuf_len(decoder, &output_bytes));
    if (result != ESP_OK) {
        goto done;
    }
    if (direct) {
        if (output_bytes <= 0 || (size_t)output_bytes != dst_stride * dst->height) {
            result = ESP_ERR_NOT_SUPPORTED;
            goto done;
        }
        io.outbuf = dst->data;
        result = s3_camera_jpeg_error(jpeg_dec_process(decoder, &io));
        if (result == ESP_OK && io.out_size != output_bytes) {
            result = ESP_ERR_INVALID_RESPONSE;
        }
        goto done;
    }

    int blocks = 0;
    result = s3_camera_jpeg_error(jpeg_dec_get_process_count(decoder, &blocks));
    if (result != ESP_OK) {
        goto done;
    }
    if (blocks <= 0 || (uint32_t)blocks > dst->height || output_bytes <= 0 ||
            (size_t)output_bytes > rgb_stride * 16U) {
        result = ESP_ERR_NOT_SUPPORTED;
        goto done;
    }
    block = jpeg_calloc_align((size_t)output_bytes, 16);
    if (!block) {
        result = ESP_ERR_NO_MEM;
        goto done;
    }
    io.outbuf = block;
    const esp_vision_libs_transform_config_t convert_gray = {
        .x_scale = 1, .y_scale = 1, .interpolation = ESP_VISION_LIBS_NEAREST,
        .aspect = ESP_VISION_LIBS_ASPECT_EXPLICIT, .rgb_channel = -1, .alpha = 255, .black_background = true,
    };
    size_t y = 0;
    for (int i = 0; i < blocks; ++i) {
        result = s3_camera_jpeg_error(jpeg_dec_process(decoder, &io));
        if (result != ESP_OK) {
            goto done;
        }
        size_t bytes = (size_t)io.out_size;
        size_t rows = bytes / rgb_stride;
        if (!rows || rows > dst->height - y || bytes > (size_t)output_bytes || bytes % rgb_stride) {
            result = ESP_ERR_INVALID_RESPONSE;
            goto done;
        }
        uint8_t *pixels = (uint8_t *)dst->data + y * dst_stride;
        if (gray) {
            // Use the same RGB565-to-gray pixel contract as the released camera.
            const esp_vision_libs_image_view_t source = {
                block, bytes, dst->width, rows, rgb_stride, ESP_VISION_LIBS_RGB565_LE,
            };
            esp_vision_libs_image_buffer_t target = {
                pixels, rows * dst_stride, dst->width, rows, dst_stride, ESP_VISION_LIBS_GRAY8,
            };
            result = jpeg_libs_error(esp_vision_libs_image_transform(NULL, &source, NULL, &convert_gray, &target));
            if (result != ESP_OK) {
                goto done;
            }
        } else {
            memcpy(pixels, block, bytes);
        }
        y += rows;
    }
    if (y != dst->height) {
        result = ESP_ERR_INVALID_RESPONSE;
    }

done:
    if (block) {
        jpeg_free_align(block);
    }
    jpeg_dec_close(decoder);
    return result;
}
#endif

esp_err_t esp_vision_jpeg_decode(esp_vision_libs_bytes_view_t encoded, esp_vision_libs_image_buffer_t *dst)
{
    if (!esp_vision_camera_is_vm_task()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!dst || !dst->data || !dst->width || !dst->height ||
            (dst->format != ESP_VISION_LIBS_GRAY8 && dst->format != ESP_VISION_LIBS_RGB565_LE)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_vision_libs_encoded_info_t info;
    esp_vision_libs_status_t status = esp_vision_libs_image_probe(encoded, &info);
    if (status != ESP_VISION_LIBS_OK || info.codec != ESP_VISION_LIBS_CODEC_JPEG) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    bool scaled = info.width != dst->width || info.height != dst->height;
    if (dst->width > info.width || dst->height > info.height ||
            (scaled && ((dst->width % 8) || (dst->height % 8)))) {
        return ESP_ERR_INVALID_SIZE;
    }
#if ESP_VISION_S3_CAMERA_JPEG
    if (!scaled && info.decoded_format == ESP_VISION_LIBS_RGB565_LE &&
            esp_vision_camera_is_private_decode_target(dst->data)) {
        if (!esp_vision_jpeg_validate(encoded.data, encoded.size_bytes, info.width, info.height)) {
            return ESP_ERR_INVALID_RESPONSE;
        }
        // Camera buffers are published only after a successful decode. The RGB
        // decoder can write them directly when aligned; gray needs one MCU row.
        esp_err_t native = s3_camera_jpeg_decode(encoded, dst);
        if (native != ESP_ERR_NOT_SUPPORTED) {
            return native;
        }
    }
#endif
    const size_t pixel_bytes = dst->format == ESP_VISION_LIBS_RGB565_LE ? 2 : 1;
    if (info.width > SIZE_MAX / pixel_bytes / info.height) {
        return ESP_ERR_NO_MEM;
    }
    const size_t stride = (size_t)info.width * pixel_bytes;
    const size_t capacity = stride * info.height;
    size_t workspace_bytes;
    if (!evl_jpeg_decode_workspace_bound(capacity, &workspace_bytes)) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t ret = jpeg_decode_workspace(workspace_bytes);
    if (ret != ESP_OK) {
        return ret;
    }
    esp_vision_libs_decode_config_t config = {.codec = ESP_VISION_LIBS_CODEC_JPEG};
    if (!scaled) {
        return jpeg_libs_error(esp_vision_libs_image_decode(s_decode_context, encoded, &config, dst));
    }

    esp_vision_libs_image_buffer_t decoded = {
        esp_vision_memory_malloc(capacity, MALLOC_CAP_8BIT), capacity, info.width, info.height, stride, dst->format
    };
    if (!decoded.data) {
        return ESP_ERR_NO_MEM;
    }
    status = esp_vision_libs_image_decode(s_decode_context, encoded, &config, &decoded);
    if (status == ESP_VISION_LIBS_OK) {
        esp_vision_libs_image_view_t source;
        status = esp_vision_libs_image_buffer_as_view(&decoded, capacity, &source);
        esp_vision_libs_resize_config_t resize = {.interpolation = ESP_VISION_LIBS_NEAREST};
        if (status == ESP_VISION_LIBS_OK) {
            status = esp_vision_libs_image_resize(s_decode_context, &source, NULL, &resize, dst);
        }
    }
    free(decoded.data);
    return jpeg_libs_error(status);
}

#if SOC_JPEG_ENCODE_SUPPORTED

#define ESP_VISION_JPEG_REUSE_DMA_LIMIT (1024U * 1024U)
#define ESP_VISION_JPEG_CPU_MAX_OUTPUT (1024UL * 1024UL)
#include "driver/jpeg_encode.h"
#include "esp_cache.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_private/esp_cache_private.h"

#define ESP_VISION_JPEG_TIMEOUT_MS (200)
// JPEG's 2D-DMA descriptors have 14-bit picture dimensions and 28-bit output length.
#define ESP_VISION_JPEG_DMA_MAX_DIMENSION ((1U << 14) - 1)
#define ESP_VISION_JPEG_DMA_MAX_OUTPUT ((1U << 28) - 1)

typedef struct {
    jpeg_encoder_handle_t encoder;
    uint8_t *input_buf;
    size_t input_buf_size;
    uint8_t *jpeg_buf;
    size_t jpeg_buf_size;
    uint8_t *cpu_buf;
    size_t cpu_buf_size;
    uint8_t *reuse_dma;
    size_t reuse_dma_size;
} esp_vision_jpeg_context_t;

static esp_vision_jpeg_context_t s_jpeg;
static bool s_jpeg_hw_unavailable;

static void esp_vision_jpeg_free_cpu_buffer(void)
{
    free(s_jpeg.cpu_buf);
    s_jpeg.cpu_buf = NULL;
    s_jpeg.cpu_buf_size = 0;
}

static void esp_vision_jpeg_free_buffers(void)
{
    esp_vision_jpeg_free_cpu_buffer();
    if (s_jpeg.input_buf != NULL) {
        free(s_jpeg.input_buf);
        s_jpeg.input_buf = NULL;
    }
    if (s_jpeg.jpeg_buf != NULL) {
        free(s_jpeg.jpeg_buf);
        s_jpeg.jpeg_buf = NULL;
    }
    s_jpeg.input_buf_size = 0;
    s_jpeg.jpeg_buf_size = 0;
}

void esp_vision_jpeg_encode_deinit(void)
{
    free(s_jpeg.reuse_dma);
    s_jpeg.reuse_dma = NULL;
    s_jpeg.reuse_dma_size = 0;
    free(s_reuse_cpu.data);
    s_reuse_cpu = (esp_vision_libs_bytes_buffer_t) {
        0
    };
    s_jpeg_hw_unavailable = false;
    if (s_jpeg.encoder != NULL) {
        jpeg_del_encoder_engine(s_jpeg.encoder);
        s_jpeg.encoder = NULL;
    }
    esp_vision_jpeg_free_buffers();
#if ESP_VISION_HAS_NEW_JPEG_ENCODER
    esp_vision_new_jpeg_free_buffers();
#endif
}

static esp_err_t esp_vision_jpeg_ensure_encoder(void)
{
    if (s_jpeg.encoder != NULL) {
        return ESP_OK;
    }

    // The IDF driver needs cache-line-aligned DMA links from the default
    // internal heap. The reserved DMA heap alone cannot satisfy that request.
    size_t cache_line_size = 0;
    const uint32_t dma_caps = MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_DEFAULT;
    if (esp_cache_get_alignment(MALLOC_CAP_SPIRAM, &cache_line_size) == ESP_OK &&
            heap_caps_get_largest_free_block(dma_caps) < cache_line_size) {
        return ESP_ERR_NO_MEM;
    }

    jpeg_encode_engine_cfg_t encoder_config = {
        .intr_priority = 0,
        .timeout_ms = ESP_VISION_JPEG_TIMEOUT_MS,
    };

    return jpeg_new_encoder_engine(&encoder_config, &s_jpeg.encoder);
}

static size_t esp_vision_jpeg_capacity(size_t raw_size)
{
    size_t capacity = raw_size + (raw_size / 2) + 4096;
    return (capacity < 16384) ? 16384 : capacity;
}

static esp_err_t esp_vision_jpeg_ensure_buffers(size_t raw_size)
{
    if ((s_jpeg.input_buf == NULL) || (s_jpeg.input_buf_size < raw_size)) {
        if (s_jpeg.input_buf != NULL) {
            free(s_jpeg.input_buf);
            s_jpeg.input_buf = NULL;
        }
        s_jpeg.input_buf_size = 0;

        jpeg_encode_memory_alloc_cfg_t input_config = {
            .buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER,
        };
        size_t allocated_size = 0;
        s_jpeg.input_buf = jpeg_alloc_encoder_mem(raw_size, &input_config, &allocated_size);
        if (s_jpeg.input_buf == NULL) {
            return ESP_ERR_NO_MEM;
        }
        s_jpeg.input_buf_size = allocated_size;
    }

    size_t jpeg_capacity = esp_vision_jpeg_capacity(raw_size);
    if ((s_jpeg.jpeg_buf == NULL) || (s_jpeg.jpeg_buf_size < jpeg_capacity)) {
        if (s_jpeg.jpeg_buf != NULL) {
            free(s_jpeg.jpeg_buf);
            s_jpeg.jpeg_buf = NULL;
        }
        s_jpeg.jpeg_buf_size = 0;

        jpeg_encode_memory_alloc_cfg_t output_config = {
            .buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER,
        };
        // IDF sets allocated_size before allocating; commit capacity only when
        // the returned buffer exists so an OOM cannot poison later retries.
        size_t allocated_size = 0;
        s_jpeg.jpeg_buf = jpeg_alloc_encoder_mem(jpeg_capacity, &output_config, &allocated_size);
        if (s_jpeg.jpeg_buf == NULL) {
            return ESP_ERR_NO_MEM;
        }
        s_jpeg.jpeg_buf_size = allocated_size;
    }

    return ESP_OK;
}

static esp_err_t esp_vision_jpeg_image_format(const esp_vision_libs_image_view_t *source,
                                              size_t *raw_size,
                                              jpeg_enc_input_format_t *src_type,
                                              jpeg_down_sampling_type_t *sub_sample)
{
    size_t bpp;
    switch (source->format) {
    case ESP_VISION_LIBS_GRAY8:
        bpp = 1;
        *src_type = JPEG_ENCODE_IN_FORMAT_GRAY;
        *sub_sample = JPEG_DOWN_SAMPLING_GRAY;
        break;
    case ESP_VISION_LIBS_RGB565_LE:
        bpp = sizeof(uint16_t);
        *src_type = JPEG_ENCODE_IN_FORMAT_RGB565;
        *sub_sample = JPEG_DOWN_SAMPLING_YUV422;
        break;
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (source->width > SIZE_MAX / bpp) {
        return ESP_ERR_INVALID_SIZE;
    }
    size_t stride = (size_t)source->width * bpp;
    if (source->stride_bytes != stride || stride > UINT32_MAX / source->height ||
            source->size_bytes < stride * source->height) {
        return ESP_ERR_INVALID_SIZE;
    }
    *raw_size = stride * source->height;
    return ESP_OK;
}

static esp_err_t esp_vision_jpeg_process(const jpeg_encode_cfg_t *config, const uint8_t *pixels,
                                         size_t raw_size, uint8_t *output, size_t capacity, size_t *jpeg_size)
{
    // IDF 5.5.4 starts DMA after the aligned JPEG header but uses the
    // entire advertised size for the payload. Keep the same private tail
    // as the standalone Libs encoder, including on the reusable out= path.
    const size_t header_reserve = 1024;
    if (capacity <= header_reserve) {
        return ESP_ERR_INVALID_SIZE;
    }
    const size_t driver_capacity = capacity - header_reserve;
    // Release every owned output cache line before IDF writes its separate,
    // cache-aligned header and starts payload DMA. Otherwise a dirty line can
    // overwrite newly encoded data before IDF's final M2C invalidation.
    // IDF writes back the borrowed input span before DMA reads it.
    esp_err_t ret = esp_cache_msync(output, capacity,
                                    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    if (ret != ESP_OK) {
        ESP_LOGW("esp_vision_jpeg", "Output cache handoff failed: ret=%d", ret);
        return ret;
    }

    uint32_t out_size = 0;
    ret = jpeg_encoder_process(s_jpeg.encoder, config, pixels, (uint32_t)raw_size,
                               output, (uint32_t)driver_capacity, &out_size);
    if (ret != ESP_OK) {
        return ret;
    }
    if (!out_size || out_size > driver_capacity) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (!esp_vision_jpeg_validate(output, out_size, config->width, config->height)) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    *jpeg_size = out_size;
    return ESP_OK;
}

static esp_err_t esp_vision_jpeg_encode_cpu(const esp_vision_libs_image_view_t *source, int quality,
                                            uint8_t **jpeg_buf, size_t *jpeg_size)
{
    // The platform owns this shared output cache and restricts its use to the
    // VM task. Libs synchronously encodes into the caller-owned fixed buffer.
    if (!esp_vision_camera_is_vm_task()) {
        ESP_LOGW("esp_vision_jpeg", "CPU fallback failed: stage=vm capacity=0 largest=%zu free=%zu",
                 heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), heap_caps_get_free_size(MALLOC_CAP_8BIT));
        return ESP_ERR_NO_MEM;
    }
    esp_vision_jpeg_free_buffers();
    // ESP_VISION_JPEG_CPU_MAX_OUTPUT is an upper bound, not a minimum allocation. Leave
    // room for allocator metadata/rounding within the largest native block;
    // total free bytes (and gc.mem_free) do not establish contiguous capacity.
    size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    size_t capacity = (largest > 64) ? largest - 64 : 0;
    if (capacity > ESP_VISION_JPEG_CPU_MAX_OUTPUT) {
        capacity = ESP_VISION_JPEG_CPU_MAX_OUTPUT;
    }
    if (capacity < 1024) {
        ESP_LOGW("esp_vision_jpeg", "CPU fallback failed: stage=capacity capacity=%zu largest=%zu free=%zu",
                 capacity, largest, heap_caps_get_free_size(MALLOC_CAP_8BIT));
        return ESP_ERR_NO_MEM;
    }
    uint8_t *scratch = esp_vision_memory_malloc(capacity, MALLOC_CAP_8BIT);
    if (scratch == NULL) {
        ESP_LOGW("esp_vision_jpeg", "CPU fallback failed: stage=scratch capacity=%zu largest=%zu free=%zu",
                 capacity, heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), heap_caps_get_free_size(MALLOC_CAP_8BIT));
        return ESP_ERR_NO_MEM;
    }
    // Match the preview hardware path's sampling when falling back to software.
    esp_vision_libs_bytes_buffer_t encoded = {.data = scratch, .capacity_bytes = capacity};
    esp_vision_libs_status_t status = esp_vision_libs_jpeg_encode_into(source, quality,
                                                                       ESP_VISION_LIBS_JPEG_422, &encoded);
    esp_err_t ret = ESP_OK;
    const char *stage = "done";
    if (status != ESP_VISION_LIBS_OK) {
        switch (status) {
        case ESP_VISION_LIBS_BUFFER_TOO_SMALL:
        case ESP_VISION_LIBS_NO_MEMORY:
            ret = ESP_ERR_NO_MEM;
            break;
        case ESP_VISION_LIBS_BUSY:
            ret = ESP_ERR_INVALID_STATE;
            break;
        case ESP_VISION_LIBS_INVALID_ARGUMENT:
            ret = ESP_ERR_INVALID_ARG;
            break;
        case ESP_VISION_LIBS_UNSUPPORTED:
            ret = ESP_ERR_NOT_SUPPORTED;
            break;
        default:
            ret = ESP_ERR_INVALID_RESPONSE;
            break;
        }
        stage = "compress";
    } else if ((encoded.data != scratch) || (encoded.size_bytes == 0) ||
               (encoded.size_bytes > capacity)) {
        ret = ESP_ERR_INVALID_SIZE;
        stage = "codec_size";
    } else if (!esp_vision_jpeg_validate(scratch, encoded.size_bytes, (uint32_t)source->width, (uint32_t)source->height)) {
        ret = ESP_ERR_INVALID_RESPONSE;
        stage = "validate";
    } else {
        // Shrink the owned scratch directly: allocating a second result while
        // scratch occupies the largest native block can fail even for a tiny
        // JPEG. Realloc may move and lose DMA alignment, so keep this CPU-only
        // cache separate from hardware buffers and never reuse it for DMA.
        uint8_t *compressed = esp_vision_memory_realloc(scratch, encoded.size_bytes, MALLOC_CAP_8BIT);
        if (compressed == NULL) {
            ret = ESP_ERR_NO_MEM;
            stage = "shrink";
        } else {
            s_jpeg.cpu_buf = compressed;
            s_jpeg.cpu_buf_size = encoded.size_bytes;
            scratch = NULL;
            *jpeg_buf = s_jpeg.cpu_buf;
            *jpeg_size = encoded.size_bytes;
        }
    }
    free(scratch);
    if (ret != ESP_OK) {
        ESP_LOGW("esp_vision_jpeg", "CPU fallback failed: stage=%s capacity=%zu largest=%zu free=%zu ret=%d",
                 stage, capacity, largest, heap_caps_get_free_size(MALLOC_CAP_8BIT), (int)ret);
    } else {
        ESP_LOGD("esp_vision_jpeg", "CPU fallback: capacity=%zu jpeg=%zu largest=%zu",
                 capacity, (size_t)encoded.size_bytes, largest);
    }
    return ret;
}

esp_err_t esp_vision_jpeg_encode(const esp_vision_libs_image_view_t *source, int quality, uint8_t **jpeg_buf, size_t *jpeg_size)
{
    if (jpeg_buf != NULL) {
        *jpeg_buf = NULL;
    }
    if (jpeg_size != NULL) {
        *jpeg_size = 0;
    }
    if ((jpeg_buf == NULL) || (jpeg_size == NULL) || (quality < 1) || (quality > 100)) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!source || !source->data || !source->width || !source->height) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t raw_size = 0;
    jpeg_enc_input_format_t src_type = JPEG_ENCODE_IN_FORMAT_RGB565;
    jpeg_down_sampling_type_t sub_sample = JPEG_DOWN_SAMPLING_YUV422;

    esp_err_t ret = esp_vision_jpeg_image_format(source, &raw_size, &src_type, &sub_sample);
    if (ret != ESP_OK) {
        return ret;
    }
    esp_vision_jpeg_free_cpu_buffer();
    ret = s_jpeg_hw_unavailable ? ESP_ERR_NO_MEM : esp_vision_jpeg_ensure_encoder();
    if (ret != ESP_OK) {
        if (ret == ESP_ERR_NO_MEM) {
            // Composite USB consumes internal DMA memory as well. Keep the
            // validated, bounded CPU path available when engine creation fails,
            // without retrying the same engine allocation on every frame.
            if (s_jpeg.encoder != NULL) {
                jpeg_del_encoder_engine(s_jpeg.encoder);
                s_jpeg.encoder = NULL;
            }
            s_jpeg_hw_unavailable = true;
            return esp_vision_jpeg_encode_cpu(source, quality, jpeg_buf, jpeg_size);
        }
        return ret;
    }
    ret = esp_vision_jpeg_ensure_buffers(raw_size);
    if (ret != ESP_OK) {
        if (ret == ESP_ERR_NO_MEM) {
            return esp_vision_jpeg_encode_cpu(source, quality, jpeg_buf, jpeg_size);
        }
        return ret;
    }

    memcpy(s_jpeg.input_buf, source->data, raw_size);

    jpeg_encode_cfg_t encode_config = {
        .height = (uint32_t)source->height,
        .width = (uint32_t)source->width,
        .src_type = src_type,
        .sub_sample = sub_sample,
        .image_quality = quality,
    };

    ret = esp_vision_jpeg_process(&encode_config, s_jpeg.input_buf, raw_size, s_jpeg.jpeg_buf,
                                  s_jpeg.jpeg_buf_size, jpeg_size);
    if (ret == ESP_OK) {
        *jpeg_buf = s_jpeg.jpeg_buf;
    }
    return ret;
}

static bool esp_vision_jpeg_direct_sampling(int quality, esp_vision_libs_subsampling_t subsampling,
                                            jpeg_down_sampling_type_t *sampling)
{
    if (subsampling == ESP_VISION_LIBS_JPEG_AUTO) {
        // Preserve the imlib JPEG API's quality-dependent chroma sampling.
        subsampling = quality <= 35 ? ESP_VISION_LIBS_JPEG_420 :
                      quality < 60 ? ESP_VISION_LIBS_JPEG_422 : ESP_VISION_LIBS_JPEG_444;
    }
    switch (subsampling) {
    case ESP_VISION_LIBS_JPEG_444:
        *sampling = JPEG_DOWN_SAMPLING_YUV444;
        return true;
    case ESP_VISION_LIBS_JPEG_422:
        *sampling = JPEG_DOWN_SAMPLING_YUV422;
        return true;
    case ESP_VISION_LIBS_JPEG_420:
        *sampling = JPEG_DOWN_SAMPLING_YUV420;
        return true;
    default:
        return false;
    }
}

static esp_err_t esp_vision_jpeg_encode_direct(const esp_vision_libs_image_view_t *source, int quality,
                                               esp_vision_libs_subsampling_t subsampling,
                                               uint8_t **jpeg_buf, size_t *jpeg_size, bool reuse)
{
    if (jpeg_buf) {
        *jpeg_buf = NULL;
    }
    if (jpeg_size) {
        *jpeg_size = 0;
    }
    if (!source || !source->data || !source->width || !source->height ||
            !jpeg_buf || !jpeg_size || quality < 1 || quality > 100) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!esp_vision_camera_is_vm_task() || (uintptr_t)source->data % 16 ||
            !esp_ptr_dma_ext_capable(source->data)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    size_t raw_size;
    jpeg_encode_cfg_t config = {
        .width = source->width,
        .height = source->height,
        .image_quality = quality,
    };
    esp_err_t ret = esp_vision_jpeg_image_format(source, &raw_size, &config.src_type, &config.sub_sample);
    if (ret != ESP_OK) {
        return ret;
    }
    if (config.src_type == JPEG_ENCODE_IN_FORMAT_RGB565 &&
            !esp_vision_jpeg_direct_sampling(quality, subsampling, &config.sub_sample)) {
        return ESP_ERR_INVALID_ARG;
    }
    // RGB565 4:4:4 exceeded the release color-error limit on P4 and S31.
    // Libs preserves the requested quality and sampling through software.
    if (config.sub_sample == JPEG_DOWN_SAMPLING_YUV444) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    const uint32_t mcu_width =
        (config.sub_sample == JPEG_DOWN_SAMPLING_YUV422 || config.sub_sample == JPEG_DOWN_SAMPLING_YUV420) ? 16 : 8;
    const uint32_t mcu_height = config.sub_sample == JPEG_DOWN_SAMPLING_YUV420 ? 16 : 8;
    // Only borrow complete MCUs so DMA stays within the producer's packed span.
    if (config.width > ESP_VISION_JPEG_DMA_MAX_DIMENSION || config.height > ESP_VISION_JPEG_DMA_MAX_DIMENSION ||
            config.width % mcu_width || config.height % mcu_height ||
            raw_size > (ESP_VISION_JPEG_DMA_MAX_OUTPUT - 4096U) / 3U * 2U ||
            !esp_ptr_dma_ext_capable((const uint8_t *)source->data + raw_size - 1)) {
        return ESP_ERR_INVALID_SIZE;
    }

    ret = s_jpeg_hw_unavailable ? ESP_ERR_NO_MEM : esp_vision_jpeg_ensure_encoder();
    if (ret != ESP_OK) {
        return ret;
    }

    // Only the synchronous out= path can borrow DMA staging across calls.
    // The existing Libs hook must always transfer an owned allocation.
    const size_t needed = esp_vision_jpeg_capacity(raw_size);
    uint8_t *output = NULL;
    size_t capacity = 0;
    if (reuse) {
        output = s_jpeg.reuse_dma;
        capacity = s_jpeg.reuse_dma_size;
        s_jpeg.reuse_dma = NULL;
        s_jpeg.reuse_dma_size = 0;
    }
    if (capacity < needed) {
        free(output);
        const jpeg_encode_memory_alloc_cfg_t output_config = {
            .buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER,
        };
        output = jpeg_alloc_encoder_mem(needed, &output_config, &capacity);
        if (!output) {
            return ESP_ERR_NO_MEM;
        }
    }
    ret = capacity > ESP_VISION_JPEG_DMA_MAX_OUTPUT ? ESP_ERR_INVALID_SIZE :
          esp_vision_jpeg_process(&config, source->data, raw_size, output, capacity, jpeg_size);
    if (ret == ESP_OK) {
        if (reuse && capacity <= ESP_VISION_JPEG_REUSE_DMA_LIMIT) {
            s_jpeg.reuse_dma = output;
            s_jpeg.reuse_dma_size = capacity;
        }
        *jpeg_buf = output;
    } else {
        free(output);
    }
    return ret;
}

bool evl_port_jpeg_encode_direct(const esp_vision_libs_image_view_t *source, int quality,
                                 esp_vision_libs_subsampling_t subsampling,
                                 uint8_t **jpeg_buf, size_t *jpeg_size)
{
    return esp_vision_jpeg_encode_direct(source, quality, subsampling, jpeg_buf, jpeg_size, false) == ESP_OK;
}

#else

static uint8_t *s_software_jpeg;
static size_t s_software_capacity;

void esp_vision_jpeg_encode_deinit(void)
{
    free(s_reuse_cpu.data);
    s_reuse_cpu = (esp_vision_libs_bytes_buffer_t) {
        0
    };
    free(s_software_jpeg);
    s_software_jpeg = NULL;
    s_software_capacity = 0;
}

esp_err_t esp_vision_jpeg_encode(const esp_vision_libs_image_view_t *source, int quality, uint8_t **jpeg_buf, size_t *jpeg_size)
{
    if (jpeg_buf) {
        *jpeg_buf = NULL;
    }
    if (jpeg_size) {
        *jpeg_size = 0;
    }
    if (!source || !source->data || !source->width || !source->height ||
            !jpeg_buf || !jpeg_size || quality < 1 || quality > 100) {
        return ESP_ERR_INVALID_ARG;
    }
    if (source->format != ESP_VISION_LIBS_GRAY8 && source->format != ESP_VISION_LIBS_RGB565_LE) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (source->size_bytes > (INT_MAX - 4096U) / 3 * 2) {
        return ESP_ERR_INVALID_SIZE;
    }
    size_t capacity = source->size_bytes + source->size_bytes / 2 + 4096;
    if (capacity < 16384) {
        capacity = 16384;
    }
    if (s_software_capacity < capacity) {
        uint8_t *buffer = esp_vision_memory_realloc(s_software_jpeg, capacity, MALLOC_CAP_8BIT);
        if (!buffer) {
            return ESP_ERR_NO_MEM;
        }
        s_software_jpeg = buffer; s_software_capacity = capacity;
    }
    esp_vision_libs_bytes_buffer_t output = {.data = s_software_jpeg, .capacity_bytes = s_software_capacity};
    esp_vision_libs_status_t status = esp_vision_libs_jpeg_encode_into(source, quality,
                                                                       source->format == ESP_VISION_LIBS_RGB565_LE ? ESP_VISION_LIBS_JPEG_420 : ESP_VISION_LIBS_JPEG_AUTO, &output);
    if (status != ESP_VISION_LIBS_OK) {
        return jpeg_libs_error(status);
    }
    if (output.data != s_software_jpeg || !output.size_bytes || output.size_bytes > s_software_capacity) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (!esp_vision_jpeg_validate(output.data, output.size_bytes, source->width, source->height)) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    *jpeg_buf = output.data; *jpeg_size = output.size_bytes;
    return ESP_OK;
}
#endif

static esp_vision_libs_status_t reserve_cpu_jpeg(void *user, size_t minimum, void **data, size_t *capacity)
{
    esp_vision_libs_bytes_buffer_t *scratch = user;
    if (scratch->capacity_bytes < minimum) {
#if defined(CONFIG_IDF_TARGET_ESP32P4) && CONFIG_ESP_SYSTEM_ALLOW_RTC_FAST_MEM_AS_HEAP
        // Small buffers can land in LP SRAM on P4. Byte-wise JPEG writes and
        // publishing the result are slow there. Keep internal RAM as fallback.
        void *larger = esp_vision_memory_realloc_preferred(scratch->data, minimum, MALLOC_CAP_8BIT,
                                                           ESP_VISION_MEMORY_PREFER_SPIRAM);
#else
        void *larger = esp_vision_memory_realloc(scratch->data, minimum, MALLOC_CAP_8BIT);
#endif
        if (!larger) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        scratch->data = larger;
        scratch->capacity_bytes = minimum;
    }
    *data = scratch->data;
    *capacity = scratch->capacity_bytes;
    return ESP_VISION_LIBS_OK;
}

static esp_vision_libs_status_t publish_jpeg(esp_vision_libs_bytes_buffer_t *out, const void *data, size_t size)
{
    out->required_bytes = size;
    if (size > out->capacity_bytes) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    memcpy(out->data, data, size);
    out->size_bytes = size;
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_jpeg_encode_into(const esp_vision_libs_image_view_t *source,
                                                     const esp_vision_libs_encode_config_t *config,
                                                     esp_vision_libs_bytes_buffer_t *out)
{
    if (!source || !source->data || !config || !out || !out->data ||
            config->codec != ESP_VISION_LIBS_CODEC_JPEG ||
            (source->format != ESP_VISION_LIBS_GRAY8 && source->format != ESP_VISION_LIBS_RGB565_LE)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const uintptr_t src = (uintptr_t)source->data, dst = (uintptr_t)out->data;
    if (src <= dst ? dst - src < source->size_bytes : src - dst < out->capacity_bytes) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!esp_vision_camera_is_vm_task()) {
        return ESP_VISION_LIBS_BUSY;
    }
    out->size_bytes = out->required_bytes = 0;
    esp_vision_libs_status_t status;
#if SOC_JPEG_ENCODE_SUPPORTED
    uint8_t *jpeg;
    size_t size;
    if (esp_vision_jpeg_encode_direct(source, config->quality, config->subsampling, &jpeg, &size, true) == ESP_OK) {
        status = publish_jpeg(out, jpeg, size);
        if (jpeg != s_jpeg.reuse_dma) {
            free(jpeg);
        }
        return status;
    }
#endif
    // Identity transform selects the software row encoder without retrying
    // the firmware hook. Its growing output can be larger than the final JPEG.
    const esp_vision_libs_transform_config_t identity = {
        .x_scale = 1, .y_scale = 1, .rgb_channel = -1, .alpha = 255, .black_background = true,
        .aspect = ESP_VISION_LIBS_ASPECT_EXPLICIT, .interpolation = ESP_VISION_LIBS_NEAREST,
    };
    esp_vision_libs_bytes_buffer_t encoded = {0};
    status = esp_vision_libs_jpeg_encode_growing(source, NULL, &identity, config,
                                                 reserve_cpu_jpeg, &s_reuse_cpu, &encoded);
    if (status == ESP_VISION_LIBS_OK) {
        status = publish_jpeg(out, encoded.data, encoded.size_bytes);
    }
    if (s_reuse_cpu.capacity_bytes > ESP_VISION_JPEG_REUSE_CPU_LIMIT || status == ESP_VISION_LIBS_NO_MEMORY) {
        free(s_reuse_cpu.data);
        s_reuse_cpu = (esp_vision_libs_bytes_buffer_t) {
            0
        };
    }
    return status;
}

esp_err_t esp_vision_jpeg_prepare(const esp_vision_image_source_t *source, int quality, esp_vision_libs_bytes_view_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    *out = (esp_vision_libs_bytes_view_t) {
        0
    };
    if (!source || quality < 1 || quality > 100) {
        return ESP_ERR_INVALID_ARG;
    }
    if (source->compressed) {
        if (source->encoded.codec != ESP_VISION_LIBS_CODEC_JPEG) {
            return ESP_ERR_NOT_SUPPORTED;
        }
        esp_vision_libs_bytes_view_t bytes = source->encoded.bytes;
        if (!bytes.data || !source->encoded.width || !source->encoded.height) {
            return ESP_ERR_INVALID_ARG;
        }
        if (!esp_vision_jpeg_validate(bytes.data, bytes.size_bytes, source->encoded.width, source->encoded.height)) {
            return ESP_ERR_INVALID_RESPONSE;
        }
        *out = bytes;
        return ESP_OK;
    }
    uint8_t *data;
    size_t size;
    esp_err_t ret = esp_vision_jpeg_encode(&source->raw, quality, &data, &size);
    if (ret == ESP_OK) {
        *out = (esp_vision_libs_bytes_view_t) {
            .data = data, .size_bytes = size
        };
    }
    return ret;
}
