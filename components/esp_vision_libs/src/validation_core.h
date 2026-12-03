/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef ESP_VISION_LIBS_CORE_VALIDATION_H
#define ESP_VISION_LIBS_CORE_VALIDATION_H
#include "esp_vision_libs_context.h"
#include <math.h>
#include <stdint.h>

/* Validation does not read pixel, tensor, model or encoded payloads. */
static inline bool evl_api_enum(int value, int last)
{
    return value >= 0 && value <= last;
}
static inline bool evl_api_array(const void *data, size_t count, size_t item_size)
{
    return item_size && count <= SIZE_MAX / item_size &&
           (!count || (data && (uintptr_t)data <= UINTPTR_MAX - count * item_size));
}
static inline bool evl_api_overlap(const void *a, size_t an, const void *b, size_t bn)
{
    if (!an || !bn) {
        return false;
    }
    return (uintptr_t)a < (uintptr_t)b + bn && (uintptr_t)b < (uintptr_t)a + an;
}
static inline bool evl_api_output(const void *descriptor, size_t descriptor_bytes,
                                  const void *data, size_t count, size_t item_size)
{
    return evl_api_array(descriptor, 1, descriptor_bytes) && evl_api_array(data, count, item_size) &&
           !evl_api_overlap(descriptor, descriptor_bytes, data, count * item_size);
}
static inline bool evl_api_layout(uint32_t w, uint32_t h, size_t stride,
                                  esp_vision_libs_pixel_format_t format, size_t *required)
{
    if (!w || !h || w > 32767 || h > 32767 || !evl_api_enum(format, ESP_VISION_LIBS_YVYU422)) {
        return false;
    }
    size_t row = w;
    if (format == ESP_VISION_LIBS_GRAY1) {
        row = ((w + 31U) / 32U) * 4U;
    } else if (format == ESP_VISION_LIBS_RGB888) {
        row *= 3;
    } else if (format == ESP_VISION_LIBS_RGB565_LE || format >= ESP_VISION_LIBS_YUYV422) {
        row *= 2;
    }
    if (stride < row || (h > 1 && stride > (SIZE_MAX - row) / (h - 1))) {
        return false;
    }
    *required = (h - 1) * stride + row;
    return true;
}
static inline bool evl_api_image(const esp_vision_libs_image_view_t *v)
{
    size_t needed = 0;
    return evl_api_array(v, 1, sizeof(*v)) && evl_api_layout(v->width, v->height, v->stride_bytes, v->format, &needed) &&
           v->size_bytes >= needed && evl_api_array(v->data, v->size_bytes, 1);
}
static inline bool evl_api_destination(const esp_vision_libs_image_buffer_t *v)
{
    size_t needed = 0;
    return evl_api_array(v, 1, sizeof(*v)) && evl_api_layout(v->width, v->height, v->stride_bytes, v->format, &needed) &&
           evl_api_output(v, sizeof(*v), v->data, v->capacity_bytes, 1);
}
static inline bool evl_api_roi(const esp_vision_libs_rect_t *r, uint32_t w, uint32_t h)
{
    return !r || (r->x >= 0 && r->y >= 0 && r->width > 0 && r->height > 0 &&
                  (uint32_t)r->x < w && (uint32_t)r->y < h &&
                  (uint32_t)r->width <= w - (uint32_t)r->x &&
                  (uint32_t)r->height <= h - (uint32_t)r->y);
}
static inline bool evl_api_mask(const esp_vision_libs_image_view_t *m, uint32_t w, uint32_t h)
{
    return !m || (evl_api_image(m) && m->width == w && m->height == h &&
                  m->format <= ESP_VISION_LIBS_RGB565_LE);
}
static inline bool evl_api_unit(float value)
{
    return isfinite(value) && value >= 0 && value <= 1;
}
static inline bool evl_api_positive(float value)
{
    return isfinite(value) && value > 0;
}
#endif /* ESP_VISION_LIBS_CORE_VALIDATION_H */
