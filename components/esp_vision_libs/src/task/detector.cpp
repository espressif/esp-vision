/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_vision_libs/task/detection.h"
#include "detector_validation.hpp"
#include "postprocess.hpp"
#include <algorithm>
#include <cmath>
#include <new>

static bool detector_config_valid(const esp_vision_libs_detector_config_t *config)
{
    if (!evl_api_array(config, 1, sizeof(*config)) || config->profile < ESP_VISION_LIBS_DETECTOR_ESPDET ||
            config->profile > ESP_VISION_LIBS_DETECTOR_YOLO11 || !config->max_results ||
            !evl_api_enum(config->preprocess.interpolation, ESP_VISION_LIBS_BICUBIC)) {
        return false;
    }
    for (unsigned i = 0; i < 3; ++i) {
        if (!std::isfinite(config->preprocess.mean[i]) || !std::isfinite(config->preprocess.std[i]) || config->preprocess.std[i] == 0) {
            return false;
        }
    }
    return true;
}

static esp_vision_libs_status_t validate_metadata(esp_vision_libs_model_t model,
                                                  esp_vision_libs_detector_profile_t profile)
{
    const unsigned mask = 1U << profile;
    if (model->validated_detector_profiles & mask) {
        return ESP_VISION_LIBS_OK;
    }
    auto status = evl_detector_metadata(model, profile);
    if (status == ESP_VISION_LIBS_OK) {
        model->validated_detector_profiles |= mask;
    }
    return status;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_espdet_prepare_workspace(
    esp_vision_libs_model_t model, const esp_vision_libs_detector_config_t *config)
{
    if (!model || !detector_config_valid(config) || config->profile != ESP_VISION_LIBS_DETECTOR_ESPDET ||
            config->preprocess.interpolation != ESP_VISION_LIBS_NEAREST) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    auto status = evl_context_enter(model->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    size_t scores;
    status = model->failed ? ESP_VISION_LIBS_MODEL_ERROR : evl_detector_metadata(model, config->profile, &scores);
    if (status == ESP_VISION_LIBS_OK) {
        // Preprocessing releases its column table before NMS allocates its candidates.
        // Preserve the existing reservation ceiling for large custom models.
        constexpr size_t maximum = 1024 * 1024;
        const size_t width = model->inputs[0].info.dimensions[2];
        const size_t columns = width > maximum / sizeof(size_t) ? maximum : width * sizeof(size_t);
        const size_t candidates = scores > maximum / sizeof(evl_candidate) ? maximum : scores * sizeof(evl_candidate);
        status = evl_workspace_reserve_empty(model->context, EVL_POOL_PSRAM, std::max(columns, candidates));
        if (status == ESP_VISION_LIBS_OK) {
            model->validated_detector_profiles |= 1U << config->profile;
        }
    }
    evl_context_leave(model->context);
    return status;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_detector_validate(esp_vision_libs_model_t model,
                                                                      const esp_vision_libs_detector_config_t *config)
{
    if (!model || !detector_config_valid(config)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config->preprocess.interpolation != ESP_VISION_LIBS_NEAREST && config->preprocess.interpolation != ESP_VISION_LIBS_BILINEAR) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    auto status = evl_context_enter(model->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    status = validate_metadata(model, config->profile);
    evl_context_leave(model->context);
    return status;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_detector_run(esp_vision_libs_model_t model,
                                                                 const esp_vision_libs_image_view_t *image, const esp_vision_libs_detector_config_t *config,
                                                                 const esp_vision_libs_detect_config_t *options, esp_vision_libs_detection_buffer_t *out)
{
    if (!model || !evl_api_image(image) || !detector_config_valid(config) || !evl_api_array(options, 1, sizeof(*options)) ||
            !evl_api_unit(options->score_threshold) || !evl_api_unit(options->nms_threshold) || !options->max_results ||
            options->max_results > config->max_results || !evl_api_array(out, 1, sizeof(*out)) ||
            !evl_api_output(out, sizeof(*out), out->items, out->capacity, sizeof(*out->items))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const void *inputs[] = {image, image->data, config, options};
    const size_t sizes[] = {sizeof(*image), image->size_bytes, sizeof(*config), sizeof(*options)};
    for (unsigned i = 0; i < 4; ++i) {
        if (evl_api_overlap(out, sizeof(*out), inputs[i], sizes[i]) ||
                evl_api_overlap(out->items, out->capacity * sizeof(*out->items), inputs[i], sizes[i])) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    if (model->info.backend != ESP_VISION_LIBS_ESPDL || !model->info.can_run_image ||
            (image->format != ESP_VISION_LIBS_GRAY8 && image->format != ESP_VISION_LIBS_RGB565_LE) ||
            (config->preprocess.interpolation != ESP_VISION_LIBS_NEAREST && config->preprocess.interpolation != ESP_VISION_LIBS_BILINEAR)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    auto status = evl_context_enter(model->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_model_alias(model, out, sizeof(*out)) || evl_context_overlaps(model->context, out, sizeof(*out)) ||
            evl_model_alias(model, out->items, out->capacity * sizeof(*out->items)) || evl_context_overlaps(model->context, out->items, out->capacity * sizeof(*out->items))) {
        evl_context_leave(model->context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    out->count = out->required_count = 0;
    status = validate_metadata(model, config->profile);
    if (status == ESP_VISION_LIBS_OK && model->failed) {
        status = ESP_VISION_LIBS_MODEL_ERROR;
    }
    const auto mark = evl_workspace_mark(model->context);
    const auto saved_preprocess = model->preprocess;
    const auto saved_family = model->task_family;
    model->preprocess = config->preprocess;
    model->task_family = config->profile == ESP_VISION_LIBS_DETECTOR_ESPDET ? ESP_VISION_LIBS_ESPDET :
                         config->profile == ESP_VISION_LIBS_DETECTOR_PEDESTRIAN ? ESP_VISION_LIBS_PEDESTRIAN : ESP_VISION_LIBS_YOLO11;
    try {
        if (status == ESP_VISION_LIBS_OK) {
            status = model->backend->evl_model_backend::image(model, image);
        }
        if (status == ESP_VISION_LIBS_OK) {
            status = model->backend->run(model->execution_mode);
        }
        evl_candidate *items = nullptr;
        size_t count = 0;
        if (status == ESP_VISION_LIBS_OK) {
            status = evl_candidates(model, options->score_threshold, options->nms_threshold, options->max_results, &items, &count);
        }
        if (status == ESP_VISION_LIBS_OK) {
            out->required_count = count;
            if (out->capacity < count) {
                status = ESP_VISION_LIBS_BUFFER_TOO_SMALL;
            } else {
                for (size_t i = 0; i < count; ++i) {
                    out->items[i] = evl_detection(items[i], image);
                }
                out->count = count;
            }
        }
    } catch (const std::bad_alloc &) {
        status = ESP_VISION_LIBS_NO_MEMORY;
    } catch (...) {
        status = ESP_VISION_LIBS_BACKEND_ERROR;
    }
    model->task_family = saved_family;
    model->preprocess = saved_preprocess;
    if (status == ESP_VISION_LIBS_BACKEND_ERROR) {
        model->failed = true;
    }
    evl_workspace_restore(model->context, mark);
    evl_context_leave(model->context);
    return status;
}
