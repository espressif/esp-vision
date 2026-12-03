/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_vision_libs/task/classification.h"
#include "model_internal.hpp"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <new>

static bool classifier_config_valid(const esp_vision_libs_classifier_config_t *config)
{
    if (!evl_api_array(config, 1, sizeof(*config)) || config->profile != ESP_VISION_LIBS_CLASSIFIER_IMAGENET ||
            !config->max_top_k || !evl_api_enum(config->preprocess.interpolation, ESP_VISION_LIBS_BICUBIC)) {
        return false;
    }
    for (unsigned i = 0; i < 3; ++i) {
        if (!std::isfinite(config->preprocess.mean[i]) || !std::isfinite(config->preprocess.std[i]) || config->preprocess.std[i] == 0) {
            return false;
        }
    }
    return true;
}

static esp_vision_libs_status_t classifier_shape(esp_vision_libs_model_t m, size_t *count)
{
    if (!m->info.can_run_image || m->info.output_count != 1 || !m->outputs) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const auto &t = m->outputs[0].info;
    if (!t.rank || !t.dimensions) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    size_t width;
    switch (t.dtype) {
    case ESP_VISION_LIBS_I8:
    case ESP_VISION_LIBS_U8:
        width = 1;
        break;
    case ESP_VISION_LIBS_I16:
    case ESP_VISION_LIBS_U16:
        width = 2;
        break;
    case ESP_VISION_LIBS_F32:
    case ESP_VISION_LIBS_I32:
        width = 4;
        break;
    default:
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    size_t n = 1;
    for (uint32_t i = 0; i < t.rank; ++i) {
        if (t.dimensions[i] <= 0 || size_t(t.dimensions[i]) > SIZE_MAX / n) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
        n *= size_t(t.dimensions[i]);
    }
    if (n > size_t(INT32_MAX) + 1 || n > SIZE_MAX / width || n * width != t.size_bytes) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    const auto &q = t.quantization;
    if (q.count > 1) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (m->info.backend == ESP_VISION_LIBS_ESPDL) {
        if (t.dtype == ESP_VISION_LIBS_F32) {
            if (q.kind != ESP_VISION_LIBS_QUANT_NONE || q.count) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
        } else if (q.kind != ESP_VISION_LIBS_QUANT_POWER_OF_TWO || q.count != 1 || !q.exponents || q.exponents[0] < -126 || q.exponents[0] > 126) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
    } else if (m->info.backend == ESP_VISION_LIBS_TFLITE) {
        if (q.kind == ESP_VISION_LIBS_QUANT_AFFINE) {
            if (q.count != 1 || !q.scales || !q.zero_points || !std::isfinite(q.scales[0]) || q.scales[0] <= 0) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
            const int32_t z = q.zero_points[0];
            if ((t.dtype == ESP_VISION_LIBS_I8 && (z < INT8_MIN || z > INT8_MAX)) ||
                    (t.dtype == ESP_VISION_LIBS_U8 && (z < 0 || z > UINT8_MAX)) ||
                    (t.dtype == ESP_VISION_LIBS_I16 && (z < INT16_MIN || z > INT16_MAX)) ||
                    (t.dtype == ESP_VISION_LIBS_U16 && (z < 0 || z > UINT16_MAX))) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
        } else if (q.kind != ESP_VISION_LIBS_QUANT_NONE || q.count) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
    } else {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    *count = n;
    return ESP_VISION_LIBS_OK;
}

static float classifier_element(const evl_tensor &tensor, size_t i)
{
    float v;
    switch (tensor.info.dtype) {
    case ESP_VISION_LIBS_F32:
        v = static_cast<const float *>(tensor.data)[i];
        break;
    case ESP_VISION_LIBS_I8:
        v = static_cast<const int8_t *>(tensor.data)[i];
        break;
    case ESP_VISION_LIBS_U8:
        v = static_cast<const uint8_t *>(tensor.data)[i];
        break;
    case ESP_VISION_LIBS_I16:
        v = static_cast<const int16_t *>(tensor.data)[i];
        break;
    case ESP_VISION_LIBS_U16:
        v = static_cast<const uint16_t *>(tensor.data)[i];
        break;
    default:
        v = static_cast<const int32_t *>(tensor.data)[i];
        break;
    }
    const auto &q = tensor.info.quantization;
    if (q.kind == ESP_VISION_LIBS_QUANT_AFFINE) {
        return (v - q.zero_points[0]) * q.scales[0];
    }
    if (q.kind == ESP_VISION_LIBS_QUANT_POWER_OF_TWO) {
        return std::ldexp(v, q.exponents[0]);
    }
    return v;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_classifier_validate(esp_vision_libs_model_t m,
                                                                        const esp_vision_libs_classifier_config_t *config, esp_vision_libs_classifier_validation_info_t *info)
{
    if (!m || !classifier_config_valid(config) || (info && (!evl_api_array(info, 1, sizeof(*info)) ||
                                                            evl_api_overlap(info, sizeof(*info), config, sizeof(*config))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config->preprocess.interpolation != ESP_VISION_LIBS_NEAREST && config->preprocess.interpolation != ESP_VISION_LIBS_BILINEAR) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    auto status = evl_context_enter(m->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (info && (evl_model_alias(m, info, sizeof(*info)) || evl_context_overlaps(m->context, info, sizeof(*info)))) {
        evl_context_leave(m->context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    size_t count = 0;
    status = classifier_shape(m, &count);
    if (status == ESP_VISION_LIBS_OK && info) {
        esp_vision_libs_classifier_validation_info_t result{m->info.labels, m->info.label_count};
#if ESP_VISION_LIBS_HAS_ESPDL
        if (!result.labels && m->info.backend == ESP_VISION_LIBS_ESPDL) {
            result.labels = evl_imagenet_labels(&result.label_count);
        }
#endif
        *info = result;
    }
    evl_context_leave(m->context);
    return status;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_classifier_run(esp_vision_libs_model_t m,
                                                                   const esp_vision_libs_image_view_t *image, const esp_vision_libs_classifier_config_t *config,
                                                                   const esp_vision_libs_classify_config_t *options, esp_vision_libs_classification_buffer_t *out)
{
    if (!m || !evl_api_image(image) || !classifier_config_valid(config) || !evl_api_array(options, 1, sizeof(*options)) ||
            !std::isfinite(options->score_threshold) || !options->top_k || options->top_k > config->max_top_k ||
            !evl_api_array(out, 1, sizeof(*out)) || !evl_api_output(out, sizeof(*out), out->items, out->capacity, sizeof(*out->items))) {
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
    if (!m->info.can_run_image || (image->format != ESP_VISION_LIBS_GRAY8 && image->format != ESP_VISION_LIBS_RGB565_LE) ||
            (config->preprocess.interpolation != ESP_VISION_LIBS_NEAREST && config->preprocess.interpolation != ESP_VISION_LIBS_BILINEAR)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    auto status = evl_context_enter(m->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_model_alias(m, out, sizeof(*out)) || evl_context_overlaps(m->context, out, sizeof(*out)) ||
            evl_model_alias(m, out->items, out->capacity * sizeof(*out->items)) || evl_context_overlaps(m->context, out->items, out->capacity * sizeof(*out->items))) {
        evl_context_leave(m->context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    out->count = out->required_count = 0;
    size_t classes = 0;
    status = classifier_shape(m, &classes);
    if (status == ESP_VISION_LIBS_OK && m->failed) {
        status = ESP_VISION_LIBS_MODEL_ERROR;
    }
    const auto mark = evl_workspace_mark(m->context);
    const size_t limit = std::min(options->top_k, classes);
    void *storage = nullptr;
    if (status == ESP_VISION_LIBS_OK && limit > SIZE_MAX / sizeof(esp_vision_libs_classification_t)) {
        status = ESP_VISION_LIBS_NO_MEMORY;
    }
    if (status == ESP_VISION_LIBS_OK) {
        status = evl_workspace_alloc(m->context, EVL_POOL_PSRAM, limit * sizeof(esp_vision_libs_classification_t), alignof(esp_vision_libs_classification_t), &storage);
    }
    if (status == ESP_VISION_LIBS_OK) {
        const auto saved = m->preprocess;
        m->preprocess = config->preprocess;
        try {
            status = m->backend->evl_model_backend::image(m, image);
            if (status == ESP_VISION_LIBS_OK) {
                status = m->backend->run(m->execution_mode);
            }
        } catch (const std::bad_alloc &) {
            status = ESP_VISION_LIBS_NO_MEMORY;
        } catch (...) {
            status = ESP_VISION_LIBS_BACKEND_ERROR;
        }
        m->preprocess = saved;
    }
    size_t used = 0;
    auto *selected = static_cast<esp_vision_libs_classification_t *>(storage);
    if (status == ESP_VISION_LIBS_OK && !m->outputs[0].data) {
        status = ESP_VISION_LIBS_MODEL_ERROR;
    }
    float maximum = -INFINITY;
    for (size_t i = 0; status == ESP_VISION_LIBS_OK && i < classes; ++i) {
        const float v = classifier_element(m->outputs[0], i);
        if (!std::isfinite(v)) {
            status = ESP_VISION_LIBS_BACKEND_ERROR;
        } else {
            maximum = std::max(maximum, v);
        }
    }
    double sum = 0;
    if (status == ESP_VISION_LIBS_OK && options->softmax) {
        for (size_t i = 0; i < classes; ++i) {
            sum += std::exp(double(classifier_element(m->outputs[0], i) - maximum));
        }
    }
    for (size_t i = 0; status == ESP_VISION_LIBS_OK && i < classes; ++i) {
        const float value = classifier_element(m->outputs[0], i);
        const float score = options->softmax ? float(std::exp(double(value - maximum)) / sum) : value;
        if (score < options->score_threshold) {
            continue;
        }
        size_t at = 0;
        while (at < used && selected[at].score >= score) {
            ++at;
        }
        if (at >= limit) {
            continue;
        }
        const size_t end = std::min(used, limit - 1);
        for (size_t j = end; j > at; --j) {
            selected[j] = selected[j - 1];
        }
        selected[at] = {static_cast<int32_t>(i), score};
        used = std::min(used + 1, limit);
    }
    if (status == ESP_VISION_LIBS_OK) {
        out->required_count = used;
        if (out->capacity < used) {
            status = ESP_VISION_LIBS_BUFFER_TOO_SMALL;
        } else {
            if (used) {
                std::memcpy(out->items, selected, used * sizeof(*selected));
            }
            out->count = used;
        }
    }
    if (status == ESP_VISION_LIBS_BACKEND_ERROR) {
        m->failed = true;
    }
    evl_workspace_restore(m->context, mark);
    evl_context_leave(m->context);
    return status;
}
