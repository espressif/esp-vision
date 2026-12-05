/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "model_internal.hpp"
#include "esp_vision_libs/task/results.h"
struct evl_candidate {
    int box[4];
    float score;
    int category, stage;
    size_t cell, order;
    bool suppressed;
};
/* Caller holds context lock and restores its workspace mark. */
esp_vision_libs_status_t evl_candidates(esp_vision_libs_model_t model, float score_threshold,
                                        float nms_threshold, size_t maximum, evl_candidate **out, size_t *count);
esp_vision_libs_detection_t evl_detection(const evl_candidate &, const esp_vision_libs_image_view_t *);
esp_vision_libs_status_t evl_pose_points(esp_vision_libs_model_t, const evl_candidate &,
                                         const esp_vision_libs_image_view_t *, float threshold, esp_vision_libs_keypoint_t *out);
