/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "esp_vision_libs/image/codec.h"

// Synchronous input for consumers that accept both raw pixels and an encoded image.
// Neither variant owns storage. Dimensions of compressed inputs are checked by the codec.
typedef struct {
    bool compressed;
    union {
        esp_vision_libs_image_view_t raw;
        struct {
            esp_vision_libs_bytes_view_t bytes;
            uint32_t width;
            uint32_t height;
            esp_vision_libs_codec_t codec;
        } encoded;
    };
} esp_vision_image_source_t;

static inline uint32_t esp_vision_image_source_width(const esp_vision_image_source_t *source)
{
    return source->compressed ? source->encoded.width : source->raw.width;
}

static inline uint32_t esp_vision_image_source_height(const esp_vision_image_source_t *source)
{
    return source->compressed ? source->encoded.height : source->raw.height;
}
