/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once
#include "esp_vision_libs/task/detection.h"
#include "model_internal.hpp"
#include <cstring>
#include <initializer_list>

/* Caller holds the context guard. Validate every tensor used by NMS before
 * the backend graph is run or its typed data pointers are accessed. */
static inline esp_vision_libs_status_t evl_detector_metadata(esp_vision_libs_model_t model,
                                                             esp_vision_libs_detector_profile_t profile,
                                                             size_t *score_elements = nullptr)
{
    if (model->info.backend != ESP_VISION_LIBS_ESPDL || !model->info.can_run_image) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (!model->outputs) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    const char *score_names[] = {"score0", "score1", "score2"};
    const char *box_names[] = {"box0", "box1", "box2"};
    const char *pico_names[] = {"bbox0", "bbox1", "bbox2"};
    size_t total_scores = 0;
    for (unsigned stage = 0; stage < 3; ++stage) {
        const esp_vision_libs_tensor_info_t *score = nullptr, *box = nullptr;
        const char *box_name = profile == ESP_VISION_LIBS_DETECTOR_PEDESTRIAN ? pico_names[stage] : box_names[stage];
        for (size_t i = 0; i < model->info.output_count; ++i) {
            const auto &candidate = model->outputs[i].info;
            if (!candidate.name) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
            if (!std::strcmp(candidate.name, score_names[stage])) {
                if (score) {
                    return ESP_VISION_LIBS_MODEL_ERROR;
                }
                score = &candidate;
            }
            if (!std::strcmp(candidate.name, box_name)) {
                if (box) {
                    return ESP_VISION_LIBS_MODEL_ERROR;
                }
                box = &candidate;
            }
        }
        if (!score || !box || score->rank != 4 || box->rank != 4 || !score->dimensions || !box->dimensions ||
                score->dimensions[0] != 1 || box->dimensions[0] != 1 || score->dimensions[1] <= 0 || score->dimensions[2] <= 0 ||
                score->dimensions[3] <= 0 || score->dimensions[1] != box->dimensions[1] || score->dimensions[2] != box->dimensions[2] ||
                score->dtype != box->dtype || (score->dtype != ESP_VISION_LIBS_I8 && score->dtype != ESP_VISION_LIBS_I16)) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
        const int channels = profile == ESP_VISION_LIBS_DETECTOR_ESPDET ? 4 : profile == ESP_VISION_LIBS_DETECTOR_PEDESTRIAN ? 32 : 64;
        if (box->dimensions[3] != channels) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
        for (const auto *tensor : {
                    score, box
                }) {
            const auto &q = tensor->quantization;
            if (q.kind != ESP_VISION_LIBS_QUANT_POWER_OF_TWO || q.count != 1 || !q.exponents || q.exponents[0] < -126 || q.exponents[0] > 126) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
            size_t bytes = tensor->dtype == ESP_VISION_LIBS_I8 ? 1 : 2;
            for (unsigned d = 1; d < 4; ++d) {
                const size_t n = static_cast<size_t>(tensor->dimensions[d]);
                if (n > SIZE_MAX / bytes) {
                    return ESP_VISION_LIBS_MODEL_ERROR;
                }
                bytes *= n;
            }
            if (bytes != tensor->size_bytes) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
        }
        if (score_elements) {
            const size_t elements = score->size_bytes / (score->dtype == ESP_VISION_LIBS_I8 ? 1 : 2);
            if (elements > SIZE_MAX - total_scores) {
                return ESP_VISION_LIBS_NO_MEMORY;
            }
            total_scores += elements;
        }
    }
    if (score_elements) {
        *score_elements = total_scores;
    }
    return ESP_VISION_LIBS_OK;
}
