/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "image_source.h"

#ifdef __cplusplus
extern "C" {
#endif

void esp_vision_jpeg_encode_deinit(void);
// The camera VM task owns the decode workspace. Release it when capture stops.
void esp_vision_jpeg_decode_deinit(void);
// Borrows the JPEG span and synchronously writes the caller's GRAY8 or RGB565 canvas
// on the camera VM task.
esp_err_t esp_vision_jpeg_decode(esp_vision_libs_bytes_view_t encoded, esp_vision_libs_image_buffer_t *dst);
// On failure available caller outputs are reset to NULL/0. A successful encode
// passes bounded JPEG structure/table/dimension checks; no full entropy decode.
// The encoder accepts packed GRAY8 or RGB565 and owns the encoded bytes until
// the next encode or deinit. Output may be CPU-only memory.
esp_err_t esp_vision_jpeg_encode(const esp_vision_libs_image_view_t *source, int quality, uint8_t **jpeg_buf, size_t *jpeg_size);
// VM-only full-frame encode. Caller storage never goes to DMA. Publish only
// complete JPEGs and retain no pointer to the caller's buffer after return.
esp_vision_libs_status_t esp_vision_jpeg_encode_into(const esp_vision_libs_image_view_t *source,
                                                     const esp_vision_libs_encode_config_t *config,
                                                     esp_vision_libs_bytes_buffer_t *out);
// Optional firmware hook for Libs. The caller frees the returned JPEG with
// free() on success. Runs on the main VM task and borrows DMA-readable input.
bool evl_port_jpeg_encode_direct(const esp_vision_libs_image_view_t *source, int quality,
                                 esp_vision_libs_subsampling_t subsampling, uint8_t **jpeg_buf, size_t *jpeg_size);
// Encodes raw input or validates and borrows an existing JPEG span. The raw
// cache or source owner sets the lifetime; asynchronous consumers copy it.
esp_err_t esp_vision_jpeg_prepare(const esp_vision_image_source_t *source, int quality, esp_vision_libs_bytes_view_t *out);

#ifdef __cplusplus
}
#endif
