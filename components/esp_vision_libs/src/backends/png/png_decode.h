/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_PNG_DECODE_H
#define EVL_PNG_DECODE_H
#include "esp_vision_libs_context.h"
/* Internal entry: context lock is held, and fixed header, dimensions,
 * capacity and external aliases have already been checked. */
esp_vision_libs_status_t evl_png_decode_locked(esp_vision_libs_context_t context,
                                               esp_vision_libs_bytes_view_t encoded, esp_vision_libs_image_buffer_t *destination,
                                               esp_vision_libs_color_t background);
#endif
