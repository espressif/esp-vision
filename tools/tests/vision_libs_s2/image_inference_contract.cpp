/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "model_internal.hpp"
#include "esp_vision_libs/task/classification.h"
extern "C" {
#include "host_port.h"
}
#include <cassert>
#include <cstdio>
#include <cstring>

const char *const *evl_imagenet_labels(size_t *count)
{
    *count = 0;
    return nullptr;
}

class ImageBackend final : public evl_model_backend {
public:
    esp_vision_libs_model_t model = nullptr;
    esp_vision_libs_status_t initialize(esp_vision_libs_model_t) override
    {
        return ESP_VISION_LIBS_OK;
    }
    esp_vision_libs_status_t run(esp_vision_libs_execution_mode_t) override
    {
        std::memcpy(model->outputs[0].data, model->inputs[0].data, model->inputs[0].info.size_bytes);
        return ESP_VISION_LIBS_OK;
    }
};
int main()
{
    test_port_reset();
    esp_vision_libs_context_config_t limits{};
    limits.persistent_internal_limit = limits.total_peak_internal_limit = 65536;
    limits.workspace_psram_bytes = 4096;
    limits.persistent_psram_limit = limits.total_peak_psram_limit = 8192;
    esp_vision_libs_context_t context = nullptr;
    assert(esp_vision_libs_context_create(&limits, &context) == ESP_VISION_LIBS_OK);
    int32_t dimensions[] = {1, 4, 4, 1};
    float input[16] = {}, backend_output[16] = {}, output_data[16] = {};
    evl_tensor input_port{}, output_port{};
    input_port.info.dtype = ESP_VISION_LIBS_F32;
    input_port.info.rank = 4;
    input_port.info.dimensions = dimensions;
    input_port.info.size_bytes = sizeof(input);
    input_port.data = input;
    output_port.info.size_bytes = sizeof(backend_output);
    output_port.info.dtype = ESP_VISION_LIBS_F32;
    output_port.info.rank = 4;
    output_port.info.dimensions = dimensions;
    output_port.data = backend_output;
    esp_vision_libs_model model{};
    ImageBackend backend;
    backend.model = &model;
    model.context = context;
    model.backend = &backend;
    model.info.backend = ESP_VISION_LIBS_TFLITE;
    model.info.input_count = model.info.output_count = 1;
    model.info.can_run_image = true;
    model.inputs = &input_port;
    model.outputs = &output_port;
    model.preprocess.mean[0] = 99;
    const uint8_t pixels[] = {1, 2, 3, 4, 5, 6, 7, 8};
    const esp_vision_libs_image_view_t image = {pixels, sizeof(pixels), 4, 2, 4, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_preprocess_config_t config{};
    config.std[0] = config.std[1] = config.std[2] = 1;
    config.letterbox = true;
    config.pad = {10, 10, 10};
    config.interpolation = ESP_VISION_LIBS_NEAREST;
    esp_vision_libs_tensor_buffer_t output = {output_data, sizeof(output_data), 0, 0};
    esp_vision_libs_preprocess_transform_t transform{};
    assert(esp_vision_libs_model_run_image(&model, &image, &config, &output, 1, &transform) == ESP_VISION_LIBS_OK);
    assert(output.size_bytes == sizeof(output_data) && output.required_bytes == sizeof(output_data));
    const float expected[] = {10, 10, 10, 10, 1, 2, 3, 4, 5, 6, 7, 8, 10, 10, 10, 10};
    assert(!std::memcmp(output_data, expected, sizeof(expected)));
    assert(transform.source_width == 4 && transform.source_height == 2);
    assert(transform.tensor_width == 4 && transform.tensor_height == 4);
    assert(transform.resized_width == 4 && transform.resized_height == 2);
    assert(transform.pad_left == 0 && transform.pad_top == 1 && transform.inverse_x == 1 && transform.inverse_y == 1);
    assert(model.preprocess.mean[0] == 99);
    esp_vision_libs_classifier_config_t classifier{};
    classifier.profile = ESP_VISION_LIBS_CLASSIFIER_IMAGENET;
    classifier.preprocess = config;
    classifier.max_top_k = SIZE_MAX;
    esp_vision_libs_classifier_validation_info_t info{reinterpret_cast<const char *const *>(1), 42};
    assert(esp_vision_libs_classifier_validate(&model, &classifier, &info) == ESP_VISION_LIBS_OK);
    assert(info.labels == nullptr && info.label_count == 0);
    const char *labels[] = {"first", "second"};
    model.info.labels = labels;
    model.info.label_count = 2;
    assert(esp_vision_libs_classifier_validate(&model, &classifier, &info) == ESP_VISION_LIBS_OK);
    assert(info.labels == labels && info.label_count == 2);
    model.info.labels = nullptr;
    model.info.label_count = 0;
    model.failed = true;
    assert(esp_vision_libs_classifier_validate(&model, &classifier, nullptr) == ESP_VISION_LIBS_OK);
    model.failed = false;
    output_port.info.size_bytes--;
    info.label_count = 42;
    assert(esp_vision_libs_classifier_validate(&model, &classifier, &info) == ESP_VISION_LIBS_MODEL_ERROR);
    assert(info.label_count == 42);
    output_port.info.size_bytes++;
    output_port.info.quantization.count = 2;
    assert(esp_vision_libs_classifier_validate(&model, &classifier, &info) == ESP_VISION_LIBS_UNSUPPORTED);
    assert(info.label_count == 42);
    output_port.info.quantization.count = 0;
    float quant_scale = 0.5f;
    int32_t zero_point = 2;
    output_port.info.quantization.kind = ESP_VISION_LIBS_QUANT_AFFINE;
    output_port.info.quantization.count = 1;
    output_port.info.quantization.scales = &quant_scale;
    output_port.info.quantization.zero_points = &zero_point;
    assert(esp_vision_libs_classifier_validate(&model, &classifier, &info) == ESP_VISION_LIBS_OK);
    output_port.info.dtype = ESP_VISION_LIBS_U8;
    output_port.info.size_bytes = 16;
    zero_point = -1;
    assert(esp_vision_libs_classifier_validate(&model, &classifier, &info) == ESP_VISION_LIBS_MODEL_ERROR);
    output_port.info.dtype = ESP_VISION_LIBS_F32;
    output_port.info.size_bytes = sizeof(backend_output);
    output_port.info.quantization = {};
    esp_vision_libs_classify_config_t options{5, 3, false};
    esp_vision_libs_classification_t results[3] {};
    esp_vision_libs_classification_buffer_t ranked{results, 3, 77, 88};
    esp_vision_libs_classification_buffer_t internal_alias{reinterpret_cast<esp_vision_libs_classification_t *>(backend_output), 1, 77, 88};
    assert(esp_vision_libs_classifier_run(&model, &image, &classifier, &options, &internal_alias) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(internal_alias.count == 77 && internal_alias.required_count == 88);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_classifier_run(&model, &image, &classifier, &options, &ranked) == ESP_VISION_LIBS_BUSY);
    assert(ranked.count == 77 && ranked.required_count == 88);
    evl_context_leave(context);
    assert(esp_vision_libs_classifier_run(&model, &image, &classifier, &options, &ranked) == ESP_VISION_LIBS_OK);
    assert(ranked.count == 3 && ranked.required_count == 3);
    assert(results[0].class_id == 0 && results[1].class_id == 1 && results[2].class_id == 2);
    assert(results[0].score == 10 && results[1].score == 10 && results[2].score == 10);
    options.softmax = true;
    options.score_threshold = 0;
    assert(esp_vision_libs_classifier_run(&model, &image, &classifier, &options, &ranked) == ESP_VISION_LIBS_OK);
    assert(ranked.count == 3 && results[0].class_id == 0 && results[0].score > 0 && results[0].score < 1);
    options.softmax = false;
    options.top_k = SIZE_MAX;
    options.score_threshold = 8;
    ranked.capacity = 3;
    assert(esp_vision_libs_classifier_run(&model, &image, &classifier, &options, &ranked) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    assert(ranked.count == 0 && ranked.required_count == 9);
    options.top_k = 3;
    options.score_threshold = 5;
    ranked.capacity = 0;
    assert(esp_vision_libs_classifier_run(&model, &image, &classifier, &options, &ranked) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    assert(ranked.count == 0 && ranked.required_count == 3);
    assert(model.preprocess.mean[0] == 99);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK);
    assert(test_port_blocks() == 0);
    std::puts("IMAGE_INFERENCE_PASS");
}
