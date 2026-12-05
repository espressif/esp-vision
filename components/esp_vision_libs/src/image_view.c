/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "validation_core.h"

esp_vision_libs_status_t esp_vision_libs_image_buffer_as_view(
    const esp_vision_libs_image_buffer_t *buffer,
    size_t valid_bytes,
    esp_vision_libs_image_view_t *out)
{
    size_t required = 0;
    if (!evl_api_destination(buffer) || !evl_api_array(out, 1, sizeof(*out)) ||
            !evl_api_layout(buffer->width, buffer->height, buffer->stride_bytes, buffer->format, &required) ||
            valid_bytes < required || valid_bytes > buffer->capacity_bytes ||
            evl_api_overlap(out, sizeof(*out), buffer, sizeof(*buffer)) ||
            evl_api_overlap(out, sizeof(*out), buffer->data, buffer->capacity_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const esp_vision_libs_image_view_t view = {
        buffer->data, valid_bytes, buffer->width, buffer->height, buffer->stride_bytes, buffer->format
    };
    *out = view;
    return ESP_VISION_LIBS_OK;
}
