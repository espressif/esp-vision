/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Borrowed, packed RGB565 little-endian or GRAY8 pixels. Native inference
// never owns or modifies this storage. No VM, VFS or imlib types are required.
typedef struct {
    int w, h;
    uint8_t *pixels;
    bool grayscale;
} esp_vision_image_view_t;

typedef struct {
    int x, y, w, h;
} esp_vision_image_rect_t;
