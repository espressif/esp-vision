/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_vision_libs/task/ocr.h"
#include "model_internal.hpp"
#include "ocr_kernel.h"
#include "evl_image.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <new>

/* OCR-specific orientation, padding and packing; caller holds the context guard. */
static esp_vision_libs_status_t ocr_rec_image_locked(esp_vision_libs_model_t m, const esp_vision_libs_image_view_t *image)
{
    const auto mark = evl_workspace_mark(m->context);
    void *packed = nullptr;
    auto status = ESP_VISION_LIBS_OK;
    esp_vision_libs_image_view_t native{};
    const auto *shape = m->inputs[0].info.dimensions;
    const int width = shape[2], height = shape[1];
    // A prepared text line needs only the model's normal channel conversion
    // and normalization. Preserve the OCR orientation rule for tall inputs.
    const bool rotate = image->height >= image->width * 1.5f;
    if (!rotate && image->format == ESP_VISION_LIBS_RGB565_LE &&
            image->width == uint32_t(width) && image->height == uint32_t(height) &&
            !evl_model_alias(m, image->data, image->size_bytes) &&
            !evl_context_overlaps(m->context, image->data, image->size_bytes)) {
        return m->backend->evl_model_backend::image(m, image);
    }
    status = evl_workspace_alloc(m->context, EVL_POOL_PSRAM, size_t(width) * height * 2, alignof(uint16_t), &packed);
    if (status == ESP_VISION_LIBS_OK) {
        auto *pixels = static_cast<uint16_t *>(packed);
        std::fill(pixels, pixels + size_t(width)*height, uint16_t(0x8410));
        const int oriented_w = rotate ? image->height : image->width, oriented_h = rotate ? image->width : image->height;
        const float scale = std::min(float(width) / oriented_w, float(height) / oriented_h);
        const int w = std::max(1, int(oriented_w * scale)), h = std::max(1, int(oriented_h * scale));
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const int ox = std::min(oriented_w - 1, int(x / scale)), oy = std::min(oriented_h - 1, int(y / scale));
                float rgb[3];
                evl_image_read_rgb(image, rotate ? oy : ox, rotate ? int(image->height) - ox - 1 : oy, rgb);
                pixels[y * width + x] = uint16_t((int(rgb[0]) >> 3) << 11 | (int(rgb[1]) >> 2) << 5 | (int(rgb[2]) >> 3));
            }
        }
        native = {packed, size_t(width)*height * 2, uint32_t(width), uint32_t(height), size_t(width) * 2, ESP_VISION_LIBS_RGB565_LE};
    }
    if (status == ESP_VISION_LIBS_OK) {
        status = m->backend->evl_model_backend::image(m, &native);
    }
    evl_workspace_restore(m->context, mark);
    return status;
}

static bool ocr_rec_raw_config_valid(const esp_vision_libs_ocr_recognizer_raw_config_t *config)
{
    if (!evl_api_array(config, 1, sizeof(*config)) || config->profile != ESP_VISION_LIBS_OCR_RECOGNIZE_CTC ||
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
static bool ocr_rec_config_valid(const esp_vision_libs_ocr_recognizer_config_t *config)
{
    return evl_api_array(config, 1, sizeof(*config)) && ocr_rec_raw_config_valid(&config->input) && config->max_text_bytes &&
           config->dictionary.size_bytes && evl_api_array(config->dictionary.data, config->dictionary.size_bytes, 1);
}
static bool ocr_rec_supported(const esp_vision_libs_ocr_recognizer_raw_config_t *config)
{
    return config->preprocess.interpolation == ESP_VISION_LIBS_NEAREST || config->preprocess.interpolation == ESP_VISION_LIBS_BILINEAR;
}
/* Caller holds the context guard. The input product bounds the packed OCR
 * workspace and the legacy sampler's signed indexes. */
static esp_vision_libs_status_t ocr_rec_metadata(esp_vision_libs_model_t model, size_t *steps, size_t *classes)
{
    if (model->info.backend != ESP_VISION_LIBS_ESPDL || !model->info.can_run_image || model->info.output_count != 1) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (!model->inputs || !model->outputs) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    const auto &input = model->inputs[0].info;
    const auto &output = model->outputs[0].info;
    if (output.dtype != ESP_VISION_LIBS_I8 || output.quantization.kind != ESP_VISION_LIBS_QUANT_POWER_OF_TWO) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (input.rank != 4 || !input.dimensions || input.dimensions[1] <= 0 || input.dimensions[2] <= 0 || input.dimensions[1] > INT_MAX - 128 || input.dimensions[2] > INT_MAX - 128 ||
            size_t(input.dimensions[1]) > size_t(INT_MAX) / size_t(input.dimensions[2]) ||
            !output.rank || !output.dimensions || output.quantization.count != 1 || !output.quantization.exponents ||
            output.quantization.exponents[0] < -126 || output.quantization.exponents[0] > 126) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    size_t elements = 1;
    for (uint32_t i = 0; i < output.rank; ++i) {
        if (output.dimensions[i] <= 0 || size_t(output.dimensions[i]) > SIZE_MAX / elements) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
        elements *= size_t(output.dimensions[i]);
    }
    const size_t nclasses = size_t(output.dimensions[output.rank - 1]);
    const size_t nsteps = elements / nclasses;
    if (elements != output.size_bytes || nsteps > SIZE_MAX / 4) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    *steps = nsteps;
    *classes = nclasses;
    return ESP_VISION_LIBS_OK;
}
static bool ocr_dictionary_shape(const esp_vision_libs_bytes_view_t &dictionary, size_t classes)
{
    return dictionary.size_bytes % 4 == 0 && dictionary.size_bytes / 4 >= classes;
}
extern "C" esp_vision_libs_status_t esp_vision_libs_ocr_recognizer_validate(esp_vision_libs_model_t model,
                                                                            const esp_vision_libs_ocr_recognizer_config_t *config)
{
    if (!model || !ocr_rec_config_valid(config)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!ocr_rec_supported(&config->input)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    auto status = evl_context_enter(model->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    size_t steps = 0, classes = 0;
    status = ocr_rec_metadata(model, &steps, &classes);
    if (status == ESP_VISION_LIBS_OK && (!ocr_dictionary_shape(config->dictionary, classes) ||
                                         !evl_ocr_dictionary_valid(config->dictionary.data, config->dictionary.size_bytes, classes))) {
        status = ESP_VISION_LIBS_MODEL_ERROR;
    }
    evl_context_leave(model->context);
    return status;
}

/* Preprocessing configuration is scoped to this guarded operation. */
static esp_vision_libs_status_t ocr_rec_execute(esp_vision_libs_model_t model, const esp_vision_libs_image_view_t *image,
                                                const esp_vision_libs_ocr_recognizer_raw_config_t *config)
{
    const auto saved_preprocess = model->preprocess;
    model->preprocess = config->preprocess;
    esp_vision_libs_status_t status;
    try {
        status = ocr_rec_image_locked(model, image);
        if (status == ESP_VISION_LIBS_OK) {
            status = model->backend->run(model->execution_mode);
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
    return status;
}
static bool ocr_rec_image_supported(const esp_vision_libs_image_view_t *image)
{
    return (image->format == ESP_VISION_LIBS_GRAY8 || image->format == ESP_VISION_LIBS_RGB565_LE) &&
           image->width <= INT_MAX - 128 && image->height <= INT_MAX - 128;
}
extern "C" esp_vision_libs_status_t esp_vision_libs_ocr_recognizer_run(esp_vision_libs_model_t model,
                                                                       const esp_vision_libs_image_view_t *image, const esp_vision_libs_ocr_recognizer_config_t *config,
                                                                       const esp_vision_libs_ocr_recognize_config_t *options, esp_vision_libs_ocr_text_t *out,
                                                                       esp_vision_libs_bytes_buffer_t *text)
{
    if (!model || !evl_api_image(image) || !ocr_rec_config_valid(config) || !evl_api_array(options, 1, sizeof(*options)) ||
            !evl_api_unit(options->score_threshold) || !options->max_text_bytes || options->max_text_bytes > config->max_text_bytes ||
            !evl_api_array(out, 1, sizeof(*out)) || !evl_api_array(text, 1, sizeof(*text)) ||
            !evl_api_output(text, sizeof(*text), text->data, text->capacity_bytes, 1)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const void *outputs[] = {out, text, text->data};
    const size_t output_sizes[] = {sizeof(*out), sizeof(*text), text->capacity_bytes};
    const void *inputs[] = {image, image->data, config, config->dictionary.data, options};
    const size_t input_sizes[] = {sizeof(*image), image->size_bytes, sizeof(*config), config->dictionary.size_bytes, sizeof(*options)};
    for (unsigned i = 0; i < 3; ++i) {
        for (unsigned j = 0; j < 3; ++j) {
            if (i < j && evl_api_overlap(outputs[i], output_sizes[i], outputs[j], output_sizes[j])) {
                return ESP_VISION_LIBS_INVALID_ARGUMENT;
            }
        }
        for (unsigned j = 0; j < 5; ++j) {
            if (evl_api_overlap(outputs[i], output_sizes[i], inputs[j], input_sizes[j])) {
                return ESP_VISION_LIBS_INVALID_ARGUMENT;
            }
        }
    }
    if (!ocr_rec_supported(&config->input) || !ocr_rec_image_supported(image) ||
            model->info.backend != ESP_VISION_LIBS_ESPDL || !model->info.can_run_image) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    auto status = evl_context_enter(model->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    for (unsigned i = 0; i < 3; ++i) {
        if (evl_model_alias(model, outputs[i], output_sizes[i]) || evl_context_overlaps(model->context, outputs[i], output_sizes[i])) {
            evl_context_leave(model->context);
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    *out = {};
    text->size_bytes = text->required_bytes = 0;
    size_t steps = 0, classes = 0;
    status = ocr_rec_metadata(model, &steps, &classes);
    if (status == ESP_VISION_LIBS_OK && !ocr_dictionary_shape(config->dictionary, classes)) {
        status = ESP_VISION_LIBS_MODEL_ERROR;
    }
    if (status == ESP_VISION_LIBS_OK && model->failed) {
        status = ESP_VISION_LIBS_MODEL_ERROR;
    }
    const auto mark = evl_workspace_mark(model->context);
    const size_t capacity = std::min(std::min(options->max_text_bytes, text->capacity_bytes), steps * 4);
    void *staging = nullptr;
    if (status == ESP_VISION_LIBS_OK && capacity) {
        status = evl_workspace_alloc(model->context, EVL_POOL_PSRAM, capacity, 1, &staging);
    }
    if (status == ESP_VISION_LIBS_OK) {
        status = ocr_rec_execute(model, image, &config->input);
    }
    if (status == ESP_VISION_LIBS_OK) {
        const auto &tensor = model->outputs[0];
        evl_ocr_text_result result{};
        if (!tensor.data || !evl_ocr_text(static_cast<const int8_t *>(tensor.data), steps, classes,
                                          std::ldexp(1.0f, tensor.info.quantization.exponents[0]), config->dictionary.data,
                                          config->dictionary.size_bytes, static_cast<uint8_t *>(staging), capacity, &result)) {
            status = ESP_VISION_LIBS_MODEL_ERROR;
        } else if (result.emitted && result.score >= options->score_threshold) {
            text->required_bytes = result.required_bytes;
            if (text->capacity_bytes < result.required_bytes || options->max_text_bytes < result.required_bytes) {
                status = ESP_VISION_LIBS_BUFFER_TOO_SMALL;
            } else {
                if (result.bytes) {
                    std::memcpy(text->data, staging, result.bytes);
                }
                text->size_bytes = result.bytes;
                out->text = {0, result.bytes};
                out->score = result.score;
            }
        }
    }
    evl_workspace_restore(model->context, mark);
    evl_context_leave(model->context);
    return status;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_ocr_recognizer_run_raw(esp_vision_libs_model_t model,
                                                                           const esp_vision_libs_image_view_t *image, const esp_vision_libs_ocr_recognizer_raw_config_t *config,
                                                                           esp_vision_libs_tensor_buffer_t *outputs, size_t output_count)
{
    if (!model || !evl_api_image(image) || !ocr_rec_raw_config_valid(config) || output_count != model->info.output_count ||
            !evl_api_array(outputs, output_count, sizeof(*outputs))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const void *inputs[] = {image, image->data, config};
    const size_t input_sizes[] = {sizeof(*image), image->size_bytes, sizeof(*config)};
    const size_t desc_bytes = output_count * sizeof(*outputs);
    for (size_t i = 0; i < output_count; ++i) {
        if (!evl_api_output(outputs, desc_bytes, outputs[i].data, outputs[i].capacity_bytes, 1)) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        for (size_t j = 0; j < i; ++j) {
            if (evl_api_overlap(outputs[i].data, outputs[i].capacity_bytes, outputs[j].data, outputs[j].capacity_bytes)) {
                return ESP_VISION_LIBS_INVALID_ARGUMENT;
            }
        }
        for (unsigned j = 0; j < 3; ++j) {
            if (evl_api_overlap(outputs, desc_bytes, inputs[j], input_sizes[j]) ||
                    evl_api_overlap(outputs[i].data, outputs[i].capacity_bytes, inputs[j], input_sizes[j])) {
                return ESP_VISION_LIBS_INVALID_ARGUMENT;
            }
        }
    }
    if (!ocr_rec_supported(config) || !ocr_rec_image_supported(image) || model->info.backend != ESP_VISION_LIBS_ESPDL || !model->info.can_run_image) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    auto status = evl_context_enter(model->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_model_alias(model, outputs, desc_bytes) || evl_context_overlaps(model->context, outputs, desc_bytes)) {
        evl_context_leave(model->context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < output_count; ++i) {
        if (evl_model_alias(model, outputs[i].data, outputs[i].capacity_bytes) ||
                evl_context_overlaps(model->context, outputs[i].data, outputs[i].capacity_bytes)) {
            evl_context_leave(model->context);
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    for (size_t i = 0; i < output_count; ++i) {
        outputs[i].size_bytes = outputs[i].required_bytes = 0;
    }
    size_t steps = 0, classes = 0;
    status = ocr_rec_metadata(model, &steps, &classes);
    if (status == ESP_VISION_LIBS_OK) {
        outputs[0].required_bytes = model->outputs[0].info.size_bytes;
        if (outputs[0].capacity_bytes < outputs[0].required_bytes) {
            status = ESP_VISION_LIBS_BUFFER_TOO_SMALL;
        }
    }
    if (status == ESP_VISION_LIBS_OK && model->failed) {
        status = ESP_VISION_LIBS_MODEL_ERROR;
    }
    const auto mark = evl_workspace_mark(model->context);
    if (status == ESP_VISION_LIBS_OK) {
        status = ocr_rec_execute(model, image, config);
    }
    if (status == ESP_VISION_LIBS_OK) {
        if (!model->outputs[0].data) {
            status = ESP_VISION_LIBS_BACKEND_ERROR;
            model->failed = true;
        } else {
            std::memcpy(outputs[0].data, model->outputs[0].data, outputs[0].required_bytes);
            outputs[0].size_bytes = outputs[0].required_bytes;
        }
    }
    if (status != ESP_VISION_LIBS_OK && status != ESP_VISION_LIBS_BUFFER_TOO_SMALL) {
        for (size_t i = 0; i < output_count; ++i) {
            outputs[i].required_bytes = 0;
        }
    }
    evl_workspace_restore(model->context, mark);
    evl_context_leave(model->context);
    return status;
}
