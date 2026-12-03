/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_vision_libs/task/ocr.h"
#include "model_internal.hpp"
#include "ocr_kernel.h"
#include <algorithm>
#include <climits>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <new>

static bool ocr_detector_config_valid(const esp_vision_libs_ocr_detector_config_t *config)
{
    if (!evl_api_array(config, 1, sizeof(*config)) || config->profile != ESP_VISION_LIBS_OCR_DETECT_DB ||
            !config->max_results || config->max_results > SIZE_MAX / sizeof(esp_vision_libs_ocr_region_t) ||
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

static esp_vision_libs_status_t ocr_detector_metadata(esp_vision_libs_model_t model, size_t *scratch)
{
    if (model->info.backend != ESP_VISION_LIBS_ESPDL || !model->info.can_run_image || model->info.output_count != 1) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (!model->outputs || !model->inputs) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    const auto &t = model->outputs[0].info;
    if (t.dtype != ESP_VISION_LIBS_I8 || t.quantization.kind != ESP_VISION_LIBS_QUANT_POWER_OF_TWO) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (t.rank != 4 || !t.dimensions || t.dimensions[0] != 1 || t.dimensions[1] <= 0 || t.dimensions[2] <= 0 || t.dimensions[3] != 1 ||
            t.quantization.count != 1 || !t.quantization.exponents || t.quantization.exponents[0] < -126 || t.quantization.exponents[0] > 126) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    const size_t width = static_cast<size_t>(t.dimensions[2]), height = static_cast<size_t>(t.dimensions[1]);
    if (width > UINT32_MAX || height >= UINT32_MAX || width > SIZE_MAX / height || width * height > UINT32_MAX ||
            width * height != t.size_bytes || !evl_ocr_scratch_size_checked(static_cast<uint32_t>(width), scratch) ||
            std::ldexp(double(width * height) * 128.0, t.quantization.exponents[0]) > double(FLT_MAX) / 2) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    return ESP_VISION_LIBS_OK;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_ocr_detector_validate(esp_vision_libs_model_t model,
                                                                          const esp_vision_libs_ocr_detector_config_t *config)
{
    if (!model || !ocr_detector_config_valid(config)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config->preprocess.interpolation != ESP_VISION_LIBS_NEAREST && config->preprocess.interpolation != ESP_VISION_LIBS_BILINEAR) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    auto status = evl_context_enter(model->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    size_t scratch = 0;
    status = ocr_detector_metadata(model, &scratch);
    evl_context_leave(model->context);
    return status;
}

struct OcrRegionSink {
    esp_vision_libs_model_t model;
    const esp_vision_libs_image_view_t *image;
    esp_vision_libs_ocr_region_t *items;
    size_t capacity, count;
};
static void ocr_emit_region(void *user, float x0, float y0, float x1, float y1, float score)
{
    auto *sink = static_cast<OcrRegionSink *>(user);
    auto *m = sink->model;
    const auto *shape = m->inputs[0].info.dimensions;
    x0 = (x0 * shape[2] - m->border_left) * m->inverse_x;
    y0 = (y0 * shape[1] - m->border_top) * m->inverse_y;
    x1 = (x1 * shape[2] - m->border_left) * m->inverse_x;
    y1 = (y1 * shape[1] - m->border_top) * m->inverse_y;
    x0 = std::max(0.0f, std::min(float(sink->image->width), x0));
    y0 = std::max(0.0f, std::min(float(sink->image->height), y0));
    x1 = std::max(x0, std::min(float(sink->image->width), x1));
    y1 = std::max(y0, std::min(float(sink->image->height), y1));
    size_t index = 0;
    while (index < sink->count && sink->items[index].score >= score) {
        ++index;
    }
    if (index >= sink->capacity) {
        return;
    }
    const size_t end = std::min(sink->count, sink->capacity - 1);
    for (size_t i = end; i > index; --i) {
        sink->items[i] = sink->items[i - 1];
    }
    const int ix = int(std::floor(x0)), iy = int(std::floor(y0)), right = int(std::ceil(x1)), bottom = int(std::ceil(y1));
    sink->items[index] = {{ix, iy, right - ix, bottom - iy}, {{float(ix), float(iy)}, {float(right), float(iy)}, {float(right), float(bottom)}, {float(ix), float(bottom)}}, score};
    sink->count = std::min(sink->count + 1, sink->capacity);
}

extern "C" esp_vision_libs_status_t esp_vision_libs_ocr_detector_run(esp_vision_libs_model_t model,
                                                                     const esp_vision_libs_image_view_t *image, const esp_vision_libs_ocr_detector_config_t *config,
                                                                     const esp_vision_libs_ocr_detect_config_t *options, esp_vision_libs_ocr_region_buffer_t *out)
{
    if (!model || !evl_api_image(image) || !ocr_detector_config_valid(config) || !evl_api_array(options, 1, sizeof(*options)) ||
            !evl_api_unit(options->pixel_threshold) || !evl_api_unit(options->score_threshold) || !std::isfinite(options->expansion) || options->expansion <= 0 ||
            !options->max_results || options->max_results > config->max_results || image->width > INT_MAX - 128 || image->height > INT_MAX - 128 ||
            !evl_api_array(out, 1, sizeof(*out)) ||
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
    size_t scratch_size = 0;
    status = ocr_detector_metadata(model, &scratch_size);
    if (status == ESP_VISION_LIBS_OK && model->failed) {
        status = ESP_VISION_LIBS_MODEL_ERROR;
    }
    const auto mark = evl_workspace_mark(model->context);
    const auto saved_preprocess = model->preprocess;
    model->preprocess = config->preprocess;
    try {
        void *scratch = nullptr, *items = nullptr;
        if (status == ESP_VISION_LIBS_OK) {
            status = evl_workspace_alloc(model->context, EVL_POOL_PSRAM, scratch_size, alignof(max_align_t), &scratch);
        }
        if (status == ESP_VISION_LIBS_OK) {
            status = evl_workspace_alloc(model->context, EVL_POOL_PSRAM, options->max_results * sizeof(*out->items), alignof(esp_vision_libs_ocr_region_t), &items);
        }
        if (status == ESP_VISION_LIBS_OK) {
            status = model->backend->evl_model_backend::image(model, image);
        }
        if (status == ESP_VISION_LIBS_OK) {
            status = model->backend->run(model->execution_mode);
        }
        if (status == ESP_VISION_LIBS_OK) {
            auto &t = model->outputs[0];
            OcrRegionSink sink{model, image, static_cast<esp_vision_libs_ocr_region_t *>(items), options->max_results, 0};
            if (!t.data || !evl_ocr_regions(static_cast<const int8_t *>(t.data), uint32_t(t.info.dimensions[2]), uint32_t(t.info.dimensions[1]),
                                            std::ldexp(1.0f, t.info.quantization.exponents[0]), options->pixel_threshold, options->score_threshold,
                                            options->expansion, scratch, ocr_emit_region, &sink)) {
                status = ESP_VISION_LIBS_BACKEND_ERROR;
            } else {
                out->required_count = sink.count;
                if (out->capacity < sink.count) {
                    status = ESP_VISION_LIBS_BUFFER_TOO_SMALL;
                } else {
                    if (sink.count) {
                        std::memcpy(out->items, items, sink.count * sizeof(*out->items));
                    }
                    out->count = sink.count;
                }
            }
        }
    } catch (const std::bad_alloc &) {
        status = ESP_VISION_LIBS_NO_MEMORY;
    } catch (...) {
        status = ESP_VISION_LIBS_BACKEND_ERROR;
    }
    model->preprocess = saved_preprocess;
    if (status == ESP_VISION_LIBS_BACKEND_ERROR) {
        model->failed = true;
    }
    evl_workspace_restore(model->context, mark);
    evl_context_leave(model->context);
    return status;
}
