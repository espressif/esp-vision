/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "driver/jpeg_decode.h"
#include "esp_vision_libs/image/codec.h"

/* Run the existing Libs JPEG preflight and guards, then decode directly to
 * caller-owned DMA storage. Unsupported layouts do not start DMA. Once DMA
 * starts, a failure can leave partial pixels, so discard the test output.
 * Use a fresh driver handle for each output format. Create, use and delete
 * only one diagnostic handle at a time. */
esp_vision_libs_status_t evl_jpeg_p4_decode_diagnostic(
    esp_vision_libs_context_t context, jpeg_decoder_handle_t engine,
    esp_vision_libs_bytes_view_t encoded, esp_vision_libs_image_buffer_t *destination);

/* Called only after the common JPEG preflight, under the Libs guards. */
esp_vision_libs_status_t evl_jpeg_p4_decode_validated(
    jpeg_decoder_handle_t engine, esp_vision_libs_bytes_view_t encoded,
    const esp_vision_libs_encoded_info_t *info, esp_vision_libs_image_buffer_t *destination);
