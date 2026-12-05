/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "esp_vision_libs/image/transform.h"

/* One board camera, with lifecycle calls serialized by the main VM task. */
void evl_ppa_camera_reserve(void);
void evl_ppa_camera_release(bool stopped);

/* The caller holds an optional Libs context and has checked public descriptors.
 * UNSUPPORTED means the backend did not write to the destination. */
esp_vision_libs_status_t evl_ppa_try_fill(esp_vision_libs_context_t context,
                                          esp_vision_libs_image_buffer_t *image,
                                          const esp_vision_libs_rect_t *rect, uint32_t pixel);

esp_vision_libs_status_t evl_ppa_try_srm(
    esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_transform_config_t *orientation,
    esp_vision_libs_image_buffer_t *destination);
esp_vision_libs_status_t evl_ppa_try_blend(
    esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *source,
    esp_vision_libs_image_buffer_t *destination, uint32_t source_x, uint32_t source_y,
    uint32_t destination_x, uint32_t destination_y, uint32_t width, uint32_t height);
