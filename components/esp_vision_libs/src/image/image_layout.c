/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_image.h"
#include "validation_image.h"

size_t evl_image_row_bytes(uint32_t width, esp_vision_libs_pixel_format_t format)
{
    size_t bytes = width;
    if (format == ESP_VISION_LIBS_GRAY1) {
        bytes = ((width + 31) / 32) * 4;
    } else if (format == ESP_VISION_LIBS_RGB888) {
        bytes *= 3;
    } else if (format == ESP_VISION_LIBS_RGB565_LE || format >= ESP_VISION_LIBS_YUYV422) {
        bytes *= 2;
    }
    return bytes;
}
bool evl_image_readonly_alias(const esp_vision_libs_image_buffer_t *dst, const void *p, size_t bytes)
{
    return p && evl_api_overlap(dst->data, dst->capacity_bytes, p, bytes);
}
bool evl_image_capacity(const esp_vision_libs_image_buffer_t *image)
{
    size_t required;
    return evl_api_layout(image->width, image->height, image->stride_bytes, image->format, &required) && image->capacity_bytes >= required;
}

bool evl_image_thresholds_valid(const esp_vision_libs_thresholds_t *t, esp_vision_libs_pixel_format_t format)
{
    for (size_t i = 0; i < t->count; ++i) {
        const esp_vision_libs_threshold_t *item = &t->items[i];
        /* A single canonical empty predicate preserves threshold positions and
         * per-item inversion without admitting arbitrary reversed intervals. */
        if (item->low[0] == 1 && item->high[0] == 0 &&
                item->low[1] == 0 && item->high[1] == 0 &&
                item->low[2] == 0 && item->high[2] == 0) {
            continue;
        }
        for (size_t c = 0; c < 3; ++c) {
            int low = format == ESP_VISION_LIBS_RGB565_LE && c ? -128 : 0;
            int high = format == ESP_VISION_LIBS_RGB565_LE ? (c ? 127 : 100) : (c ? 0 : (format == ESP_VISION_LIBS_GRAY1 ? 1 : 255));
            if (item->low[c] < low || item->high[c] > high || item->low[c] > item->high[c]) {
                return false;
            }
        }
    }
    return true;
}

esp_vision_libs_status_t evl_image_pair(const esp_vision_libs_image_view_t *s, const esp_vision_libs_rect_t *roi,
                                        esp_vision_libs_image_buffer_t *d, const void *config, size_t size, const esp_vision_libs_image_view_t *mask, bool in_place)
{
    bool same = in_place && s->data == d->data && s->width == d->width && s->height == d->height && s->format == d->format && s->stride_bytes == d->stride_bytes;
    return evl_image_pair_validate(s, roi, d, config, size, mask, same);
}
esp_vision_libs_status_t evl_image_pair_validate(const esp_vision_libs_image_view_t *s, const esp_vision_libs_rect_t *roi,
                                                 esp_vision_libs_image_buffer_t *d, const void *config, size_t size, const esp_vision_libs_image_view_t *mask, bool allow_pixel_alias)
{
    if ((!allow_pixel_alias && evl_api_overlap(s->data, s->size_bytes, d->data, d->capacity_bytes)) ||
            evl_image_readonly_alias(d, s, sizeof(*s)) || evl_api_overlap(s->data, s->size_bytes, d, sizeof(*d)) ||
            evl_image_readonly_alias(d, roi, sizeof(*roi)) || evl_image_readonly_alias(d, config, size) ||
            (mask && (evl_image_readonly_alias(d, mask, sizeof(*mask)) || evl_image_readonly_alias(d, mask->data, mask->size_bytes)))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return ESP_VISION_LIBS_OK;
}
