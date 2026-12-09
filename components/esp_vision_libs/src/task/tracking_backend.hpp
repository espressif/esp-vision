/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once
#include "esp_vision_libs/task/tracking.h"

esp_vision_libs_status_t evl_tracker_backend_create(esp_vision_libs_context_t context, const esp_vision_libs_tracker_config_t *config, esp_vision_libs_tracker_t *out);
esp_vision_libs_status_t evl_tracker_backend_init(esp_vision_libs_tracker_t tracker, const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi,
                                                  const esp_vision_libs_asset_source_t *template_source = nullptr,
                                                  size_t template_arena_limit_bytes = SIZE_MAX);
esp_vision_libs_status_t evl_tracker_backend_update(esp_vision_libs_tracker_t tracker, const esp_vision_libs_image_view_t *image, const esp_vision_libs_track_config_t *config, esp_vision_libs_track_result_t *out);
esp_vision_libs_status_t evl_tracker_backend_destroy(esp_vision_libs_tracker_t *tracker);
