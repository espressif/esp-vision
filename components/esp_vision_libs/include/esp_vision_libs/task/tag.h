/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/task/tag.h
 * @brief AprilTag detection and pose.
 * @details Functions require ESP_VISION_LIBS_HAS_FEATURES. families is a nonzero mask of supported
 *     family bits. Pose requires finite positive fx/fy and finite cx/cy in image pixels; without
 *     pose all four are zero. Rotation fields use radians.
 */
#ifndef ESP_VISION_LIBS_TASK_TAG_H
#define ESP_VISION_LIBS_TASK_TAG_H

#include "esp_vision_libs_context.h"
#include "esp_vision_libs/task/result_allocator.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ESP_VISION_LIBS_TAG16H5 = 1,
    ESP_VISION_LIBS_TAG25H7 = 2,
    ESP_VISION_LIBS_TAG25H9 = 4,
    ESP_VISION_LIBS_TAG36H10 = 8,
    ESP_VISION_LIBS_TAG36H11 = 16,
    ESP_VISION_LIBS_TAG_ARTOOLKIT = 32
} esp_vision_libs_tag_family_t;

typedef struct {
    esp_vision_libs_rect_t box;
    esp_vision_libs_point_t corners[4];
    uint32_t id;
    esp_vision_libs_tag_family_t family;
    float centroid_x, centroid_y, rotation_radians, decision_margin, goodness;
    uint32_t hamming;
    bool pose_valid;
    float translation[3], rotation_radians_xyz[3];
} esp_vision_libs_apriltag_t;

typedef struct {
    esp_vision_libs_apriltag_t *items;
    size_t capacity, count, required_count;
} esp_vision_libs_apriltag_buffer_t;

typedef struct {
    uint32_t families;
    bool estimate_pose;
    float fx, fy, cx, cy;
    size_t max_results;
} esp_vision_libs_apriltags_config_t;

#if ESP_VISION_LIBS_HAS_FEATURES
/**
 * @brief Detect the selected AprilTag families, optionally estimating pose.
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
esp_vision_libs_status_t esp_vision_libs_find_apriltags(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_apriltags_config_t *config,
    esp_vision_libs_apriltag_buffer_t *out);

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
esp_vision_libs_status_t esp_vision_libs_find_apriltags_with_allocator(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_apriltags_config_t *config,
    const esp_vision_libs_result_allocator_t *allocator,
    esp_vision_libs_apriltag_buffer_t *out);

#endif

#ifdef __cplusplus
}
#endif
#endif
