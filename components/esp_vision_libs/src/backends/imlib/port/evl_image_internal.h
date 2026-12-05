/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_IMAGE_INTERNAL_H
#define EVL_IMAGE_INTERNAL_H
#include "evl_image.h"
#include "validation_image.h"
#include "imlib.h"
#include "evl_imlib_platform.h"
image_hint_t evl_image_hints(const esp_vision_libs_transform_config_t *config);
pixformat_t evl_image_pixformat(esp_vision_libs_pixel_format_t format);
void evl_native_debayer_rgb565_roi(image_t *dst, const image_t *src, rectangle_t roi);
image_t evl_image_stage(const esp_vision_libs_image_view_t *view);
/* Only pass the result to backends that do not write through image.data. */
bool evl_image_is_packed(const esp_vision_libs_image_view_t *view);
image_t evl_image_borrow_or_stage(esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *view);
image_t evl_image_stage_buffer(const esp_vision_libs_image_buffer_t *buffer);
void evl_image_commit(const image_t *native, esp_vision_libs_image_buffer_t *buffer, const esp_vision_libs_rect_t *roi);
rectangle_t evl_image_roi(const esp_vision_libs_image_view_t *view, const esp_vision_libs_rect_t *roi);
void evl_image_threshold_list(const esp_vision_libs_thresholds_t *thresholds, list_t *list);
void evl_image_rgb888_render(const esp_vision_libs_image_view_t *source,
                             const rectangle_t *roi,
                             const esp_vision_libs_transform_config_t *config,
                             const esp_vision_libs_image_view_t *background,
                             esp_vision_libs_image_buffer_t *output, int x, int y);

static inline esp_vision_libs_line_t evl_image_export_line(const find_lines_list_lnk_data_t *n)
{
    return (esp_vision_libs_line_t) {
        .segment = {{n->line.x1, n->line.y1}, {n->line.x2, n->line.y2}}, .magnitude = n->magnitude, .theta_degrees = n->theta, .rho = n->rho
    };
}
#endif
