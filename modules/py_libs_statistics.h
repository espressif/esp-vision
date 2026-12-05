/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "esp_vision_image_compat.h"
#include "py/mpconfig.h"
#include "esp_vision_libs_context.h"
void py_libs_get_histogram(histogram_t *out, image_t *image, rectangle_t *roi, list_t *thresholds, bool invert, image_t *difference);
void py_libs_get_percentile(percentile_t *out, uint32_t format, histogram_t *histogram, float fraction);
void py_libs_get_threshold(threshold_t *out, uint32_t format, histogram_t *histogram);
void py_libs_image_statistics(statistics_t *out, image_t *image, rectangle_t *roi, list_t *thresholds,
                              bool invert, image_t *difference, const histogram_t *bins);
void py_libs_get_statistics(statistics_t *out, uint32_t format, histogram_t *histogram);
bool py_libs_get_regression(find_lines_list_lnk_data_t *out, image_t *image, rectangle_t *roi,
                            unsigned x_stride, unsigned y_stride, list_t *thresholds, bool invert,
                            unsigned area_threshold, unsigned pixels_threshold, bool robust);
void py_libs_edges(image_t *image, rectangle_t *roi, int low, int high, bool canny);
#if ESP_VISION_LIBS_HAS_FEATURES
float py_libs_template(image_t *image, image_t *needle, rectangle_t *roi, int step, rectangle_t *out, bool downsample);
void py_libs_find_eye(image_t *image, point_t *center, rectangle_t *roi);
#endif
