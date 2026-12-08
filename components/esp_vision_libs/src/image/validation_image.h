/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef ESP_VISION_LIBS_IMAGE_VALIDATION_H
#define ESP_VISION_LIBS_IMAGE_VALIDATION_H
#include "esp_vision_libs/image/transform.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/math.h"
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/statistics.h"
#include "validation_core.h"
#include <limits.h>
#include <math.h>
#include <string.h>

#if ESP_VISION_LIBS_HAS_IMAGE
static inline bool evl_api_color(const esp_vision_libs_color_value_t *v)
{
    int32_t a = v->channels[0], b = v->channels[1], c = v->channels[2];
    switch (v->space) {
    case ESP_VISION_LIBS_COLOR_BINARY:
        return a >= 0 && a <= 1 && b == 0 && c == 0;
    case ESP_VISION_LIBS_COLOR_GRAY:
        return a >= 0 && a <= 255 && b == 0 && c == 0;
    case ESP_VISION_LIBS_COLOR_RGB:
        return a >= 0 && a <= 255 && b >= 0 && b <= 255 && c >= 0 && c <= 255;
    case ESP_VISION_LIBS_COLOR_LAB:
        return a >= 0 && a <= 100 && b >= -128 && b <= 127 && c >= -128 && c <= 127;
    case ESP_VISION_LIBS_COLOR_YUV:
        return a >= 0 && a <= 255 && b >= -128 && b <= 127 && c >= -128 && c <= 127;
    default:
        return false;
    }
}
#endif
#if ESP_VISION_LIBS_HAS_IMAGE
static inline bool evl_api_window(uint32_t radius, size_t *area)
{
    if ((uint64_t)radius * 2U + 1U > SIZE_MAX) {
        return false;
    }
    size_t side = (size_t)radius * 2U + 1U;
    if (side > SIZE_MAX / side || side * side > SIZE_MAX / sizeof(int32_t)) {
        return false;
    }
    *area = side * side;
    return true;
}
static inline bool evl_api_filter(const esp_vision_libs_filter_config_t *c, const esp_vision_libs_image_view_t *v)
{
    size_t area = 0;
    return c && evl_api_window(c->radius, &area) && evl_api_mask(c->mask, v->width, v->height);
}
static inline bool evl_api_thresholds(const esp_vision_libs_thresholds_t *t)
{
    return t && evl_api_array(t->items, t->count, sizeof(*t->items));
}
static inline bool evl_api_transform(const esp_vision_libs_transform_config_t *c, uint32_t w, uint32_t h)
{
    return c && evl_api_positive(c->x_scale) && evl_api_positive(c->y_scale) &&
           evl_api_enum(c->interpolation, ESP_VISION_LIBS_BICUBIC) &&
           evl_api_enum(c->aspect, ESP_VISION_LIBS_ASPECT_IGNORE) &&
           c->rgb_channel >= -1 && c->rgb_channel <= 2 &&
           ((!c->color_palette && !c->color_palette_count) ||
            (c->color_palette && c->color_palette_count == 256 && evl_api_array(c->color_palette, 256, sizeof(uint16_t)))) &&
           ((!c->alpha_palette && !c->alpha_palette_count) ||
            (c->alpha_palette && c->alpha_palette_count == 256 && evl_api_array(c->alpha_palette, 256, 1))) &&
           evl_api_mask(c->mask, w, h);
}
static inline bool evl_api_operand(const esp_vision_libs_operand_t *o)
{
    return o && evl_api_enum(o->kind, ESP_VISION_LIBS_OPERAND_COLOR) &&
           (o->kind == ESP_VISION_LIBS_OPERAND_IMAGE ? evl_api_image(o->image) : o->image == NULL);
}
static inline bool evl_api_histogram(const esp_vision_libs_histogram_view_t *h)
{
    if (!h || !evl_api_enum(h->channels, ESP_VISION_LIBS_CHANNEL_LAB)) {
        return false;
    }
    for (size_t i = 0; i < 3; ++i) {
        bool used = i == 0 || h->channels == ESP_VISION_LIBS_CHANNEL_LAB;
        if ((used ? h->bin_count[i] < 2 : h->bin_count[i] != 0) ||
                !evl_api_array(h->bins[i], h->bin_count[i], sizeof(float))) {
            return false;
        }
    }
    return true;
}
static inline bool evl_api_histogram_config(const esp_vision_libs_histogram_config_t *c,
                                            const esp_vision_libs_image_view_t *v)
{
    if (!c || !evl_api_thresholds(&c->thresholds)) {
        return false;
    }
    for (size_t i = 0; i < 3; ++i) {
        bool used = i == 0 || v->format == ESP_VISION_LIBS_RGB565_LE;
        if ((used ? c->bin_count[i] < 2 : c->bin_count[i] != 0) ||
                c->bin_count[i] > INT_MAX || c->bin_count[i] > UINT32_MAX / sizeof(float)) {
            return false;
        }
    }
    return !c->difference || (evl_api_image(c->difference) &&
                              c->difference->width == v->width && c->difference->height == v->height &&
                              c->difference->format == v->format);
}
#endif
#endif /* ESP_VISION_LIBS_IMAGE_VALIDATION_H */
