/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/task/pose.h
 * @brief Caller-configured pose estimation.
 * @details Functions require ESP_VISION_LIBS_HAS_ESPDL. COCO17 produces 17 keypoints per pose. The
 *     caller owns both pose and keypoint buffers; each pose range indexes the companion keypoints.
 *     Validation reports keypoints_per_pose and does not allocate a task object.
 */
#ifndef ESP_VISION_LIBS_TASK_POSE_H
#define ESP_VISION_LIBS_TASK_POSE_H

#include "esp_vision_libs/model/model.h"
#include "esp_vision_libs/task/results.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ESP_VISION_LIBS_POSE_INVALID = 0,
    ESP_VISION_LIBS_POSE_COCO17 = 1
} esp_vision_libs_pose_profile_t;

typedef struct {
    esp_vision_libs_pose_profile_t profile;
    esp_vision_libs_preprocess_config_t preprocess;
    size_t max_results;
} esp_vision_libs_pose_task_config_t;

typedef struct {
    size_t keypoints_per_pose;
} esp_vision_libs_pose_validation_info_t;

#if ESP_VISION_LIBS_HAS_ESPDL
/**
 * @brief Validate COCO17 tensor metadata and report keypoints per pose.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] info Optional validation information; NULL skips publication. Metadata pointers
 *     remain borrowed from the model.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_pose_task_validate(
    esp_vision_libs_model_t model,
    const esp_vision_libs_pose_task_config_t *config,
    esp_vision_libs_pose_validation_info_t *info);

/**
 * @brief Export pose detections and their caller-owned keypoint ranges.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in] options Required per-call thresholds and result limits; no persistent task object is created.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @param[in,out] keypoints Caller-owned keypoint array; pose ranges index this buffer.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_pose_task_run(
    esp_vision_libs_model_t model,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_pose_task_config_t *config,
    const esp_vision_libs_pose_config_t *options,
    esp_vision_libs_pose_buffer_t *out,
    esp_vision_libs_keypoint_buffer_t *keypoints);

#endif
#ifdef __cplusplus
}
#endif
#endif /* ESP_VISION_LIBS_TASK_POSE_H */
