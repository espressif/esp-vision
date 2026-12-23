/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "codec_backend.h"
#include "driver/jpeg_encode.h"
#include "esp_cache.h"
#include "esp_memory_utils.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

// Older IDF releases (including 5.5.4) use the entire advertised capacity
// for DMA *after* the cache-aligned JPEG header. Keep a private tail for
// that header even if the generated stream exceeds the requested capacity.
enum { JPEG_HEADER_RESERVE = 1024 };

struct esp_vision_libs_jpeg_encoder {
    jpeg_encoder_handle_t engine;
    uint8_t *buffer;
    size_t capacity;
    atomic_bool busy;
};

esp_vision_libs_status_t esp_vision_libs_jpeg_encoder_create(size_t dma_bytes, esp_vision_libs_jpeg_encoder_t *out)
{
    if (!out) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (!evl_jpeg_dma_size_valid(dma_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_jpeg_encoder_t encoder = evl_port_alloc(sizeof(*encoder), EVL_POOL_INTERNAL);
    if (!encoder) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    atomic_init(&encoder->busy, false);
    const jpeg_encode_memory_alloc_cfg_t memory = {.buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER};
    encoder->buffer = jpeg_alloc_encoder_mem(dma_bytes + JPEG_HEADER_RESERVE, &memory, &encoder->capacity);
    if (!encoder->buffer) {
        evl_port_free(encoder);
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    encoder->capacity -= JPEG_HEADER_RESERVE;
    const jpeg_encode_engine_cfg_t config = {.timeout_ms = 200};
    esp_err_t err = jpeg_new_encoder_engine(&config, &encoder->engine);
    if (err != ESP_OK) {
        free(encoder->buffer);
        evl_port_free(encoder);
        return err == ESP_ERR_NO_MEM ? ESP_VISION_LIBS_NO_MEMORY : ESP_VISION_LIBS_BACKEND_ERROR;
    }
    *out = encoder;
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_libs_jpeg_encoder_destroy(esp_vision_libs_jpeg_encoder_t *encoder)
{
    if (!encoder) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_jpeg_encoder_t handle = *encoder;
    if (!handle) {
        return ESP_VISION_LIBS_OK;
    }
    if (atomic_exchange(&handle->busy, true)) {
        return ESP_VISION_LIBS_BUSY;
    }
    if (jpeg_del_encoder_engine(handle->engine) != ESP_OK) {
        atomic_store(&handle->busy, false);
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    free(handle->buffer);
    evl_port_free(handle);
    *encoder = NULL;
    return ESP_VISION_LIBS_OK;
}

static size_t encode_packed(esp_vision_libs_jpeg_encoder_t encoder, const esp_vision_libs_image_view_t *image,
                            int quality, esp_vision_libs_subsampling_t subsampling)
{
    const bool gray = image->format == ESP_VISION_LIBS_GRAY8;
    if (!gray && subsampling == ESP_VISION_LIBS_JPEG_AUTO) {
        subsampling = quality <= 35 ? ESP_VISION_LIBS_JPEG_420 :
                      quality < 60 ? ESP_VISION_LIBS_JPEG_422 : ESP_VISION_LIBS_JPEG_444;
    }
    // Match the firmware's 4:4:4 color guard. Only submit complete MCUs
    // within DMA2D's 14-bit geometry and the borrowed pixel span.
    const bool yuv420 = !gray && subsampling == ESP_VISION_LIBS_JPEG_420;
    if ((!gray && subsampling == ESP_VISION_LIBS_JPEG_444) ||
            image->width >= (1U << 14) || image->height >= (1U << 14) ||
            image->width % (gray ? 8 : 16) || image->height % (yuv420 ? 16 : 8) || (uintptr_t)image->data % 16) {
        return 0;
    }
    const uint8_t *pixels = image->data;
    const size_t bytes = image->stride_bytes * image->height;
    if (!esp_ptr_dma_ext_capable(pixels) || !esp_ptr_dma_ext_capable(pixels + bytes - 1)) {
        return 0;
    }
    const jpeg_encode_cfg_t config = {
        .width = image->width, .height = image->height, .image_quality = quality,
        .src_type = gray ? JPEG_ENCODE_IN_FORMAT_GRAY : JPEG_ENCODE_IN_FORMAT_RGB565,
        .sub_sample = gray ? JPEG_DOWN_SAMPLING_GRAY : yuv420 ? JPEG_DOWN_SAMPLING_YUV420 : JPEG_DOWN_SAMPLING_YUV422,
    };
    // IDF writes back the input. Hand off all private output lines before
    // the driver's CPU header writes and DMA payload transfer.
    uint32_t size = 0;
    if (esp_cache_msync(encoder->buffer, encoder->capacity + JPEG_HEADER_RESERVE,
                        ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE) != ESP_OK ||
            jpeg_encoder_process(encoder->engine, &config, pixels, bytes, encoder->buffer,
                                 encoder->capacity, &size) != ESP_OK || size > encoder->capacity) {
        return 0;
    }
    // DMA may count padding following EOI. Never scan outside the reported
    // range or accept a marker embedded inside a header as the end of a scan.
    while (size && (encoder->buffer[size - 1] == 0 || encoder->buffer[size - 1] == 0xff)) {
        --size;
    }
    return esp_vision_libs_jpeg_validate(encoder->buffer, size, image->width, image->height) ? size : 0;
}

esp_vision_libs_status_t evl_p4_jpeg_encode(
    esp_vision_libs_jpeg_encoder_t encoder, const esp_vision_libs_image_view_t *image,
    int quality, esp_vision_libs_subsampling_t subsampling, esp_vision_libs_bytes_buffer_t *out)
{
    if (atomic_exchange(&encoder->busy, true)) {
        return ESP_VISION_LIBS_BUSY;
    }
    size_t size = encode_packed(encoder, image, quality, subsampling);
    esp_vision_libs_status_t status = ESP_VISION_LIBS_OK;
    if (!size) {
        status = evl_imlib_jpeg_encode_into(image, quality, subsampling, out);
    } else if (size > out->capacity_bytes) {
        status = ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    } else {
        memcpy(out->data, encoder->buffer, size);
        out->size_bytes = out->required_bytes = size;
    }
    atomic_store(&encoder->busy, false);
    return status;
}
