/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/task/geometry.h
 * @brief Geometric feature detection.
 * @details Functions require ESP_VISION_LIBS_HAS_FEATURES. Inputs support GRAY8/RGB565_LE. Sampling
 *     strides and max_results are positive; circle radii satisfy 2<=r_min<=r_max and fit the ROI.
 *     Coordinates are in source pixels; line theta is in degrees.
 */
#ifndef ESP_VISION_LIBS_TASK_GEOMETRY_H
#define ESP_VISION_LIBS_TASK_GEOMETRY_H

#include "esp_vision_libs_context.h"
#include "esp_vision_libs/task/result_allocator.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    esp_vision_libs_circle_geometry_t circle;
    uint32_t magnitude;
} esp_vision_libs_circle_t;

typedef struct {
    esp_vision_libs_rect_t box;
    esp_vision_libs_point_t corners[4];
    uint32_t magnitude;
} esp_vision_libs_rectangle_t;

typedef struct {
    esp_vision_libs_line_t *items;
    size_t capacity, count, required_count;
} esp_vision_libs_line_buffer_t;

typedef struct {
    esp_vision_libs_circle_t *items;
    size_t capacity, count, required_count;
} esp_vision_libs_circle_buffer_t;

typedef struct {
    esp_vision_libs_rectangle_t *items;
    size_t capacity, count, required_count;
} esp_vision_libs_rectangle_buffer_t;

typedef struct {
    uint32_t x_stride, y_stride, threshold, theta_margin, rho_margin;
    size_t max_results;
} esp_vision_libs_lines_config_t;

typedef struct {
    uint32_t merge_distance, max_theta_diff, threshold;
    size_t max_results;
} esp_vision_libs_line_segments_config_t;

typedef struct {
    uint32_t x_stride, y_stride, threshold, x_margin, y_margin, r_margin, r_min, r_max, r_step;
    size_t max_results;
} esp_vision_libs_circles_config_t;

typedef struct {
    uint32_t threshold;
    size_t max_results;
} esp_vision_libs_rectangles_config_t;

#if ESP_VISION_LIBS_HAS_FEATURES
/**
 * @brief Detect circles within the configured radius range.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_find_circles(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_circles_config_t *config,
    esp_vision_libs_circle_buffer_t *out);

/**
 * @brief Detect in one scan and allocate storage for the detected results.
 * @param[in] context Live context with workspace as required by the fixed-buffer variant.
 * @param[in] image Borrowed immutable image descriptor and pixels.
 * @param[in] roi Borrowed rectangle; NULL selects the full image.
 * @param[in] config Borrowed detector settings and output limits.
 * @param[in] allocator Borrowed synchronous allocator; see esp_vision_libs_allocate_results_fn.
 * @param[in,out] out Zero-initialized result descriptor. On success, holds caller-owned storage
 *     and actual counts.
 * @return ESP_VISION_LIBS_OK on success, ESP_VISION_LIBS_BUFFER_TOO_SMALL if the output
 *     limits or the returned capacities are insufficient, or another Libs failure status.
 *     Failure publishes no storage or results. Only insufficient capacity reports requirements.
 */
esp_vision_libs_status_t esp_vision_libs_find_circles_with_allocator(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_circles_config_t *config,
    const esp_vision_libs_result_allocator_t *allocator,
    esp_vision_libs_circle_buffer_t *out);

/**
 * @brief Detect and merge line segments.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_find_line_segments(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_line_segments_config_t *config,
    esp_vision_libs_line_buffer_t *out);

/**
 * @brief Detect in one scan and allocate storage for the detected results.
 * @param[in] context Live context with workspace as required by the fixed-buffer variant.
 * @param[in] image Borrowed immutable image descriptor and pixels.
 * @param[in] roi Borrowed rectangle; NULL selects the full image.
 * @param[in] config Borrowed detector settings and output limits.
 * @param[in] legacy_axis_gradients Use the legacy gradient direction rule for axis-aligned edges. False selects the native default.
 * @param[in] allocator Borrowed synchronous allocator; see esp_vision_libs_allocate_results_fn.
 * @param[in,out] out Zero-initialized result descriptor. On success, holds caller-owned storage
 *     and actual counts.
 * @return ESP_VISION_LIBS_OK on success, ESP_VISION_LIBS_BUFFER_TOO_SMALL if the output
 *     limits or the returned capacities are insufficient, or another Libs failure status.
 *     Failure publishes no storage or results. Only insufficient capacity reports requirements.
 */
esp_vision_libs_status_t esp_vision_libs_find_line_segments_with_allocator(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_line_segments_config_t *config,
    bool legacy_axis_gradients,
    const esp_vision_libs_result_allocator_t *allocator,
    esp_vision_libs_line_buffer_t *out);

/**
 * @brief Detect lines using configured sampling strides and merge margins.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_find_lines(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_lines_config_t *config,
    esp_vision_libs_line_buffer_t *out);

/**
 * @brief Detect in one scan and allocate storage for the detected results.
 * @param[in] context Live context with workspace as required by the fixed-buffer variant.
 * @param[in] image Borrowed immutable image descriptor and pixels.
 * @param[in] roi Borrowed rectangle; NULL selects the full image.
 * @param[in] config Borrowed detector settings and output limits.
 * @param[in] legacy_axis_angles Use the legacy Hough rule for exactly axis-aligned angles. False selects the native default.
 * @param[in] allocator Borrowed synchronous allocator; see esp_vision_libs_allocate_results_fn.
 * @param[in,out] out Zero-initialized result descriptor. On success, holds caller-owned storage
 *     and actual counts.
 * @return ESP_VISION_LIBS_OK on success, ESP_VISION_LIBS_BUFFER_TOO_SMALL if the output
 *     limits or the returned capacities are insufficient, or another Libs failure status.
 *     Failure publishes no storage or results. Only insufficient capacity reports requirements.
 */
esp_vision_libs_status_t esp_vision_libs_find_lines_with_allocator(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_lines_config_t *config,
    bool legacy_axis_angles,
    const esp_vision_libs_result_allocator_t *allocator,
    esp_vision_libs_line_buffer_t *out);

/**
 * @brief Detect quadrilaterals and export rectangle records.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_find_rectangles(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_rectangles_config_t *config,
    esp_vision_libs_rectangle_buffer_t *out);

/**
 * @brief Detect in one scan and allocate storage for the detected results.
 * @param[in] context Live context with workspace as required by the fixed-buffer variant.
 * @param[in] image Borrowed immutable image descriptor and pixels.
 * @param[in] roi Borrowed rectangle; NULL selects the full image.
 * @param[in] config Borrowed detector settings and output limits.
 * @param[in] strict_local_peaks Require a strict local maximum for each candidate corner. False selects the native default.
 * @param[in] allocator Borrowed synchronous allocator; see esp_vision_libs_allocate_results_fn.
 * @param[in,out] out Zero-initialized result descriptor. On success, holds caller-owned storage
 *     and actual counts.
 * @return ESP_VISION_LIBS_OK on success, ESP_VISION_LIBS_BUFFER_TOO_SMALL if the output
 *     limits or the returned capacities are insufficient, or another Libs failure status.
 *     Failure publishes no storage or results. Only insufficient capacity reports requirements.
 */
esp_vision_libs_status_t esp_vision_libs_find_rectangles_with_allocator(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_rectangles_config_t *config,
    bool strict_local_peaks,
    const esp_vision_libs_result_allocator_t *allocator,
    esp_vision_libs_rectangle_buffer_t *out);

#endif

#ifdef __cplusplus
}
#endif
#endif
