/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "esp_vision_libs/image/transform.h"

/* The caller supplies disjoint, 16-byte-aligned spans and a positive
 * multiple of 16 pixels. YUV422 RGB spans start on an even source pixel. */
typedef void evl_pie_conversion_blocks_fn(const uint8_t *source, uint8_t *destination, size_t pixels);

/* A NULL result retains the portable backend and the same public entry point. */
evl_pie_conversion_blocks_fn *evl_pie_conversion_for(
    esp_vision_libs_pixel_format_t source, esp_vision_libs_pixel_format_t destination, uint32_t left);
