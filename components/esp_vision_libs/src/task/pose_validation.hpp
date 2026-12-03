/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once
#include "detector_validation.hpp"

/* The caller holds the context guard; validate every keypoint tensor before access. */
static inline esp_vision_libs_status_t evl_pose_metadata(esp_vision_libs_model_t model)
{
    auto status = evl_detector_metadata(model, ESP_VISION_LIBS_DETECTOR_YOLO11);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    const char *scores[] = {"score0", "score1", "score2"};
    const char *points[] = {"kpt0", "kpt1", "kpt2"};
    for (unsigned stage = 0; stage < 3; ++stage) {
        const esp_vision_libs_tensor_info_t *score = nullptr, *point = nullptr;
        for (size_t i = 0; i < model->info.output_count; ++i) {
            const auto &t = model->outputs[i].info;
            if (!std::strcmp(t.name, scores[stage])) {
                score = &t;
            }
            if (!std::strcmp(t.name, points[stage])) {
                if (point) {
                    return ESP_VISION_LIBS_MODEL_ERROR;
                }
                point = &t;
            }
        }
        if (!point || point->rank != 4 || !point->dimensions || point->dimensions[0] != 1 ||
                point->dimensions[1] != score->dimensions[1] || point->dimensions[2] != score->dimensions[2] ||
                point->dimensions[3] != 51 || point->dtype != score->dtype ||
                point->quantization.kind != ESP_VISION_LIBS_QUANT_POWER_OF_TWO || point->quantization.count != 1 ||
                !point->quantization.exponents || point->quantization.exponents[0] < -126 || point->quantization.exponents[0] > 126) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
        size_t bytes = point->dtype == ESP_VISION_LIBS_I8 ? 1 : 2;
        for (unsigned d = 1; d < 4; ++d) {
            const size_t n = static_cast<size_t>(point->dimensions[d]);
            if (n > SIZE_MAX / bytes) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
            bytes *= n;
        }
        if (bytes != point->size_bytes) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
    }
    return ESP_VISION_LIBS_OK;
}
