/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32P4 && !CONFIG_FREERTOS_UNICORE && CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
#define ESP_VISION_POSE_WORKER 1
#include "esp_vision_libs/task/pose.h"

struct esp_vision_pose_job_t {
    esp_vision_libs_model_t model;
    esp_vision_libs_image_view_t image;
    esp_vision_libs_pose_task_config_t config;
    esp_vision_libs_pose_config_t options;
    esp_vision_libs_pose_buffer_t poses;
    esp_vision_libs_keypoint_buffer_t points;
    esp_vision_libs_status_t status;
};

// The VM owns the job and reusable storage through completion, including on exceptions.
esp_vision_libs_status_t esp_vision_pose_start(esp_vision_pose_job_t *job, uint8_t **storage, size_t *capacity);
bool esp_vision_pose_pending();
void esp_vision_pose_wait_tick();
#endif
