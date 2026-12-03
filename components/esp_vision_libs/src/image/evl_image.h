/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_IMAGE_H
#define EVL_IMAGE_H
#include "esp_vision_libs/image/transform.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/math.h"
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/statistics.h"
#include "evl_resource.h"
#ifdef __cplusplus
extern "C" {
#endif
size_t evl_image_row_bytes(uint32_t width, esp_vision_libs_pixel_format_t format);
int evl_image_color(esp_vision_libs_pixel_format_t format, esp_vision_libs_color_t color);
bool evl_image_capacity(const esp_vision_libs_image_buffer_t *image);
bool evl_image_readonly_alias(const esp_vision_libs_image_buffer_t *dst, const void *p, size_t bytes);
bool evl_image_thresholds_valid(const esp_vision_libs_thresholds_t *thresholds, esp_vision_libs_pixel_format_t format);
esp_vision_libs_status_t evl_image_pair_validate(const esp_vision_libs_image_view_t *source,
                                                 const esp_vision_libs_rect_t *roi, esp_vision_libs_image_buffer_t *destination,
                                                 const void *config, size_t config_size, const esp_vision_libs_image_view_t *mask, bool allow_pixel_alias);
esp_vision_libs_status_t evl_image_pair(const esp_vision_libs_image_view_t *source,
                                        const esp_vision_libs_rect_t *roi, esp_vision_libs_image_buffer_t *destination,
                                        const void *config, size_t config_size, const esp_vision_libs_image_view_t *mask, bool in_place);
/* Internal callers validate the image and coordinates before sampling. */
void evl_image_read_rgb(const esp_vision_libs_image_view_t *image, uint32_t x, uint32_t y, float rgb[3]);
bool evl_image_mask_pixel(const esp_vision_libs_image_view_t *mask, int x, int y);
uint32_t evl_image_read_native(const esp_vision_libs_image_view_t *image, uint32_t x, uint32_t y);
void evl_image_write_native(esp_vision_libs_image_buffer_t *image, uint32_t x, uint32_t y, uint32_t pixel);
/* Copy validated non-overlapping views, preserving stride padding and unused bitmap bits. */
void evl_image_copy_rows(const esp_vision_libs_image_view_t *source, uint32_t x, uint32_t y,
                         esp_vision_libs_image_buffer_t *destination);
#ifdef __cplusplus
}
#endif
#endif
