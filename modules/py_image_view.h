/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "image_source.h"
struct image;
bool py_image_borrow_pixels(const struct image *image, esp_vision_libs_image_view_t *out);
bool py_image_borrow_source(const struct image *image, esp_vision_image_source_t *out);
