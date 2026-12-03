/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "postprocess.hpp"
#include <new>
#include "esp_vision_libs/task/pose.h"
#include "pose_validation.hpp"
#include <cmath>

static bool pose_task_config_valid(const esp_vision_libs_pose_task_config_t *config)
{
    if (!evl_api_array(config, 1, sizeof(*config)) || config->profile != ESP_VISION_LIBS_POSE_COCO17 ||
            !config->max_results || config->max_results > SIZE_MAX / (17 * sizeof(esp_vision_libs_keypoint_t)) ||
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

extern "C" esp_vision_libs_status_t esp_vision_libs_pose_task_validate(esp_vision_libs_model_t model,
                                                                       const esp_vision_libs_pose_task_config_t *config, esp_vision_libs_pose_validation_info_t *info)
{
    if (!model || !pose_task_config_valid(config) || (info && (!evl_api_array(info, 1, sizeof(*info)) ||
                                                               evl_api_overlap(info, sizeof(*info), config, sizeof(*config))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config->preprocess.interpolation != ESP_VISION_LIBS_NEAREST && config->preprocess.interpolation != ESP_VISION_LIBS_BILINEAR) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    auto status = evl_context_enter(model->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (info && (evl_model_alias(model, info, sizeof(*info)) || evl_context_overlaps(model->context, info, sizeof(*info)))) {
        evl_context_leave(model->context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    status = evl_pose_metadata(model);
    if (status == ESP_VISION_LIBS_OK && info) {
        *info = {17};
    }
    evl_context_leave(model->context);
    return status;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_pose_task_run(esp_vision_libs_model_t model,
                                                                  const esp_vision_libs_image_view_t *image, const esp_vision_libs_pose_task_config_t *config,
                                                                  const esp_vision_libs_pose_config_t *options, esp_vision_libs_pose_buffer_t *out,
                                                                  esp_vision_libs_keypoint_buffer_t *points)
{
    if (!model || !evl_api_image(image) || !pose_task_config_valid(config) || !evl_api_array(options, 1, sizeof(*options)) ||
            !evl_api_unit(options->score_threshold) || !evl_api_unit(options->nms_threshold) || !evl_api_unit(options->keypoint_threshold) ||
            !options->max_results || options->max_results > config->max_results || !evl_api_array(out, 1, sizeof(*out)) ||
            !evl_api_array(points, 1, sizeof(*points)) || !evl_api_output(out, sizeof(*out), out->items, out->capacity, sizeof(*out->items)) ||
            !evl_api_output(points, sizeof(*points), points->items, points->capacity, sizeof(*points->items))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const void *outputs[] = {out, out->items, points, points->items};
    const size_t output_sizes[] = {sizeof(*out), out->capacity * sizeof(*out->items), sizeof(*points), points->capacity * sizeof(*points->items)};
    const void *inputs[] = {image, image->data, config, options};
    const size_t input_sizes[] = {sizeof(*image), image->size_bytes, sizeof(*config), sizeof(*options)};
    for (unsigned i = 0; i < 4; ++i) {
        for (unsigned j = 0; j < 4; ++j) {
            if (evl_api_overlap(outputs[i], output_sizes[i], inputs[j], input_sizes[j]) ||
                    (i < j && evl_api_overlap(outputs[i], output_sizes[i], outputs[j], output_sizes[j]))) {
                return ESP_VISION_LIBS_INVALID_ARGUMENT;
            }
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
    for (unsigned i = 0; i < 4; ++i) {
        if (evl_model_alias(model, outputs[i], output_sizes[i]) || evl_context_overlaps(model->context, outputs[i], output_sizes[i])) {
            evl_context_leave(model->context);
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    out->count = out->required_count = points->count = points->required_count = 0;
    status = evl_pose_metadata(model);
    if (status == ESP_VISION_LIBS_OK && model->failed) {
        status = ESP_VISION_LIBS_MODEL_ERROR;
    }
    const auto mark = evl_workspace_mark(model->context);
    const auto saved_preprocess = model->preprocess;
    const auto saved_family = model->task_family;
    model->preprocess = config->preprocess;
    model->task_family = ESP_VISION_LIBS_POSE;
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
        if (status == ESP_VISION_LIBS_OK && count > options->max_results) {
            status = ESP_VISION_LIBS_BACKEND_ERROR;
        }
        if (status == ESP_VISION_LIBS_OK) {
            out->required_count = count;
            points->required_count = count * 17;
            if (out->capacity < count || points->capacity < count * 17) {
                status = ESP_VISION_LIBS_BUFFER_TOO_SMALL;
            } else {
                esp_vision_libs_keypoint_t scratch[17];
                for (size_t i = 0; i < count && status == ESP_VISION_LIBS_OK; ++i) {
                    status = evl_pose_points(model, items[i], image, options->keypoint_threshold, scratch);
                }
                if (status == ESP_VISION_LIBS_OK) {
                    for (size_t i = 0; i < count; ++i) {
                        evl_pose_points(model, items[i], image, options->keypoint_threshold, points->items + i * 17);
                        out->items[i] = {evl_detection(items[i], image), {i * 17, 17}};
                    }
                    out->count = count;
                    points->count = count * 17;
                }
            }
        }
    } catch (const std::bad_alloc &) {
        status = ESP_VISION_LIBS_NO_MEMORY;
    } catch (...) {
        status = ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (status != ESP_VISION_LIBS_OK && status != ESP_VISION_LIBS_BUFFER_TOO_SMALL) {
        out->required_count = points->required_count = 0;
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
