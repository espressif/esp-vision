/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file results.h
 * @details Types are always declared. Records and payload arrays are caller-owned.
 *     capacity/count/required_count measure elements; byte buffers use
 *     capacity_bytes/size_bytes/required_bytes. Offsets and ranges reference the companion array,
 *     not pointers into library memory. Boxes and keypoints are mapped to source-image coordinates.
 *     Scores and thresholds are dimensionless; task-specific valid flags must be checked.
 * @brief Backend-independent model task results and parameters.
 *
 * Variable-length records and byte payloads refer to caller-owned buffers.
 * API availability still depends on the configured execution backend.
 */
#ifndef ESP_VISION_LIBS_TASK_RESULTS_H
#define ESP_VISION_LIBS_TASK_RESULTS_H

#include "esp_vision_libs_context.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    esp_vision_libs_rect_t box;
    float score;
    int32_t class_id;
} esp_vision_libs_detection_t;

typedef struct {
    float x, y, score;
    bool valid;
} esp_vision_libs_keypoint_t;

typedef struct {
    esp_vision_libs_detection_t detection;
    esp_vision_libs_range_t keypoints;
} esp_vision_libs_pose_t;

typedef struct {
    esp_vision_libs_rect_t box;
    esp_vision_libs_pointf_t corners[4];
    float score;
} esp_vision_libs_ocr_region_t;

typedef struct {
    esp_vision_libs_bytes_ref_t text;
    float score;
} esp_vision_libs_ocr_text_t;

typedef struct {
    esp_vision_libs_detection_t *items;
    size_t capacity, count, required_count;
} esp_vision_libs_detection_buffer_t;

typedef struct {
    esp_vision_libs_keypoint_t *items;
    size_t capacity, count, required_count;
} esp_vision_libs_keypoint_buffer_t;

typedef struct {
    esp_vision_libs_pose_t *items;
    size_t capacity, count, required_count;
} esp_vision_libs_pose_buffer_t;

typedef struct {
    esp_vision_libs_ocr_region_t *items;
    size_t capacity, count, required_count;
} esp_vision_libs_ocr_region_buffer_t;

typedef struct {
    float score_threshold, nms_threshold;
    size_t max_results;
} esp_vision_libs_detect_config_t;

typedef struct {
    float score_threshold, nms_threshold, keypoint_threshold;
    size_t max_results;
} esp_vision_libs_pose_config_t;

typedef struct {
    float pixel_threshold, score_threshold, expansion;
    size_t max_results;
} esp_vision_libs_ocr_detect_config_t;

typedef struct {
    float score_threshold;
    size_t max_text_bytes;
} esp_vision_libs_ocr_recognize_config_t;

typedef struct {
    int32_t class_id;
    float score;
} esp_vision_libs_classification_t;

typedef struct {
    esp_vision_libs_classification_t *items;
    size_t capacity, count, required_count;
} esp_vision_libs_classification_buffer_t;

typedef struct {
    float score_threshold;
    size_t top_k;
    bool softmax;
} esp_vision_libs_classify_config_t;

#ifdef __cplusplus
}
#endif
#endif /* ESP_VISION_LIBS_TASK_RESULTS_H */
