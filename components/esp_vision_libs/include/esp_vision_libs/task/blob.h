/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/task/blob.h
 * @brief Threshold-connected blobs.
 * @details Functions require ESP_VISION_LIBS_HAS_FEATURES. GRAY1/GRAY8/RGB565_LE thresholds use the
 *     domains documented in the component C API guide. At most 32 thresholds are accepted, one per uint32_t
 *     threshold_code bit. Histogram ranges index the companion uint32_t array. Callbacks execute
 *     synchronously and must not retain temporary views. See each operation for reentry rules.
 *     Capacity errors do not undo callback side effects. Never automatically replay a
 *     callback-bearing request.
 */
#ifndef ESP_VISION_LIBS_TASK_BLOB_H
#define ESP_VISION_LIBS_TASK_BLOB_H

#include "esp_vision_libs/image/types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    esp_vision_libs_rect_t box;
    esp_vision_libs_point_t corners[4], min_corners[4];
    uint32_t pixels, perimeter, threshold_code, merged_count;
    float centroid_x, centroid_y, rotation_radians, roundness;
    float elongation, density, compactness, solidity, convexity;
    esp_vision_libs_segment_t major_axis, minor_axis;
    esp_vision_libs_circle_geometry_t enclosing_circle;
    esp_vision_libs_ellipse_geometry_t enclosed_ellipse;
    esp_vision_libs_range_t x_histogram, y_histogram;
} esp_vision_libs_blob_t;

typedef struct {
    esp_vision_libs_blob_t *items;
    size_t capacity, count, required_count;
} esp_vision_libs_blob_buffer_t;

typedef struct {
    const esp_vision_libs_blob_t *blob;
    const uint32_t *histogram_bins;
    size_t histogram_count;
} esp_vision_libs_blob_view_t;

typedef esp_vision_libs_status_t (*esp_vision_libs_blob_filter_fn)(
    void *user,
    const esp_vision_libs_blob_view_t *blob,
    bool *accept);

typedef esp_vision_libs_status_t (*esp_vision_libs_blob_merge_fn)(
    void *user,
    const esp_vision_libs_blob_view_t *left,
    const esp_vision_libs_blob_view_t *right,
    bool *accept);

typedef struct {
    esp_vision_libs_blob_filter_fn filter;
    esp_vision_libs_blob_merge_fn merge;
    void *user;
} esp_vision_libs_blob_callbacks_t;

typedef struct {
    esp_vision_libs_thresholds_t thresholds;
    uint32_t x_stride, y_stride;
    uint32_t area_threshold, pixels_threshold;
    bool merge;
    int32_t margin;
    size_t x_hist_bins_max, y_hist_bins_max;
    size_t max_results;
} esp_vision_libs_blobs_config_t;

#if ESP_VISION_LIBS_HAS_FEATURES
/**
 * @brief Detect threshold-connected blobs with optional filter and merge callbacks.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in] callbacks Optional callbacks and user state; views expire on return. Do not reenter
 *     Libs or block on its users.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @param[in,out] histogram_bins Caller-owned blob histogram bins; result ranges index this array.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_find_blobs(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_blobs_config_t *config,
    const esp_vision_libs_blob_callbacks_t *callbacks,
    esp_vision_libs_blob_buffer_t *out,
    esp_vision_libs_u32_buffer_t *histogram_bins);

/**
 * @brief Consume a single result from @ref esp_vision_libs_find_blobs_each.
 * @param[in] user Caller-provided state.
 * @param[in] result Temporary view of the blob and its histogram bins.
 * @return ESP_VISION_LIBS_OK to continue, or any other status to stop delivery.
 */
typedef esp_vision_libs_status_t (*esp_vision_libs_blob_result_fn)(
    void *user, const esp_vision_libs_blob_view_t *result);

/**
 * @brief Detect and deliver final blobs in result order after one scan.
 *
 * Optional filter and merge callbacks run during detection. The result callback receives a
 * borrowed view valid only until it returns. Callbacks may call Libs with another context while
 * this operation is paused. They must return normally and preserve the input's lifetime and layout.
 * @param[in] context Optional context. NULL selects Libs-managed workspace for this call.
 * @param[in] image Borrowed image descriptor and readable pixels.
 * @param[in] roi Optional source-image rectangle. NULL selects the full image.
 * @param[in] config Required detection configuration with thresholds and maximum result count.
 * @param[in] callbacks Optional filter and merge callbacks with their separate user state.
 * @param[in] result Required callback for each final blob and its histogram bins.
 * @param[in] user Caller state passed to result, or NULL.
 * @return ESP_VISION_LIBS_OK on success, ESP_VISION_LIBS_CALLBACK_ERROR on callback failure, or
 *     ESP_VISION_LIBS_BUFFER_TOO_SMALL if the result count exceeds the configured maximum.
 *     Other errors use esp_vision_libs_status_t.
 */
esp_vision_libs_status_t esp_vision_libs_find_blobs_each(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_blobs_config_t *config,
    const esp_vision_libs_blob_callbacks_t *callbacks,
    esp_vision_libs_blob_result_fn result,
    void *user);

#endif

#ifdef __cplusplus
}
#endif
#endif
