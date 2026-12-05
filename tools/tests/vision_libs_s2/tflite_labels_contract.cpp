/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "model_internal.hpp"
#include "esp_vision_libs/task/classification.h"
extern "C" {
#include "host_port.h"
}
#include <cassert>
#include <cstring>
#include <new>
#include <cstdio>

/* A model backend stub isolates the TFLite-only model-load path. The public
 * model implementation and context allocator remain the production sources. */
static size_t backend_initializations;
static size_t backend_alias_checks;
static bool missing_ports;
static esp_vision_libs_status_t mock_image_status = ESP_VISION_LIBS_UNSUPPORTED;
static esp_vision_libs_status_t mock_run_status = ESP_VISION_LIBS_UNSUPPORTED;
class labels_backend final : public evl_model_backend {
public:
    bool aliases(const void *, size_t) const override
    {
        ++backend_alias_checks;
        return false;
    }
    esp_vision_libs_status_t initialize(esp_vision_libs_model_t model) override
    {
        ++backend_initializations;
        if (missing_ports) {
            return ESP_VISION_LIBS_OK;
        }
        auto status = evl_model_ports(model, 1, 1);
        if (status == ESP_VISION_LIBS_OK) {
            static const int32_t shape[] = {1, 1, 1, 3};
            model->inputs[0].info.dtype = ESP_VISION_LIBS_I8;
            model->inputs[0].info.rank = 4;
            model->inputs[0].info.dimensions = shape;
            model->inputs[0].info.size_bytes = 3;
            static uint8_t input_bytes[3], output_bytes[1];
            model->inputs[0].data = input_bytes;
            model->outputs[0].data = output_bytes;
            model->outputs[0].info.size_bytes = sizeof(output_bytes);
        }
        return status;
    }
    esp_vision_libs_status_t run(esp_vision_libs_execution_mode_t) override
    {
        return mock_run_status;
    }
};

esp_vision_libs_status_t evl_model_backend::image(esp_vision_libs_model_t model, const esp_vision_libs_image_view_t *)
{
    if (mock_image_status == ESP_VISION_LIBS_OK) {
        model->resized_width = model->resized_height = 1;
        model->inverse_x = model->inverse_y = 1;
        model->border_left = model->border_top = 0;
    }
    return mock_image_status;
}

esp_vision_libs_status_t evl_model_image_locked(esp_vision_libs_model_t model, const esp_vision_libs_image_view_t *)
{
    return model->failed ? ESP_VISION_LIBS_MODEL_ERROR : ESP_VISION_LIBS_UNSUPPORTED;
}

esp_vision_libs_status_t evl_tflite_create(esp_vision_libs_model_t model)
{
    void *storage = nullptr;
    auto status = evl_model_alloc(model, sizeof(labels_backend), alignof(labels_backend), &storage);
    if (status == ESP_VISION_LIBS_OK) {
        model->backend_storage = storage;
        model->backend = new (storage) labels_backend;
    }
    return status;
}

int main()
{
    test_port_reset();
    esp_vision_libs_context_config_t limits{};
    limits.persistent_internal_limit = limits.total_peak_internal_limit = 65536;
    limits.persistent_psram_limit = limits.total_peak_psram_limit = 65536;
    limits.workspace_psram_bytes = 1024;
    esp_vision_libs_context_t context = nullptr;
    assert(esp_vision_libs_context_create(&limits, &context) == ESP_VISION_LIBS_OK);
    static const uint8_t weights[] = {1, 2, 3};
    static const uint8_t labels[] = {'c', 'a', 't', '\n', 0xe7, 0x8c, 0xab, '\n'};
    esp_vision_libs_asset_source_t weights_source{ESP_VISION_LIBS_MEMORY_COPY, nullptr, weights, sizeof(weights)};
    esp_vision_libs_asset_source_t labels_source{ESP_VISION_LIBS_MEMORY_COPY, nullptr, labels, sizeof(labels)};
    esp_vision_libs_model_config_t config{};
    config.backend = ESP_VISION_LIBS_TFLITE;
    config.weights = weights_source; config.labels = &labels_source;
    config.arena_limit_bytes = 4096;
    esp_vision_libs_preprocess_config_t preprocess{};
    preprocess.std[0] = preprocess.std[1] = preprocess.std[2] = 1;
    preprocess.interpolation = ESP_VISION_LIBS_NEAREST;
    esp_vision_libs_model_t model = nullptr;
    assert(esp_vision_libs_model_load(context, &config, &model) == ESP_VISION_LIBS_OK);
    auto existing_model = model;
    assert(esp_vision_libs_model_load(context, &config, &model) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(model == existing_model);
    esp_vision_libs_model_info_t info{};
    assert(esp_vision_libs_model_get_info(model, &info) == ESP_VISION_LIBS_OK);
    assert(info.label_count == 2);
    assert(info.can_run_image);
    assert(backend_alias_checks == 0);
    esp_vision_libs_tensor_info_t tensor_info;
    std::memset(&tensor_info, 0xa5, sizeof(tensor_info));
    unsigned char saved_tensor_info[sizeof(tensor_info)];
    std::memcpy(saved_tensor_info, &tensor_info, sizeof(tensor_info));
    assert(esp_vision_libs_model_get_tensor_info(model, ESP_VISION_LIBS_INPUT, 1, &tensor_info) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(std::memcmp(saved_tensor_info, &tensor_info, sizeof(tensor_info)) == 0);
    assert(backend_alias_checks == 0);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_model_get_info(model, &info) == ESP_VISION_LIBS_OK);
    esp_vision_libs_execution_mode_t mode = ESP_VISION_LIBS_EXECUTION_AUTO;
    assert(esp_vision_libs_model_get_execution_mode(model, &mode) == ESP_VISION_LIBS_BUSY);
    assert(mode == ESP_VISION_LIBS_EXECUTION_AUTO && backend_alias_checks == 0);
    evl_context_leave(context);
    uint8_t input_bytes[3] = {1, 2, 3}, output_byte = 0x5a;
    const esp_vision_libs_tensor_view_t input = {input_bytes, sizeof(input_bytes)};
    esp_vision_libs_tensor_buffer_t output = {&output_byte, 1, 77, 88};
    assert(esp_vision_libs_model_run(model, &input, 0, &output, 1) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(output.size_bytes == 77 && output.required_bytes == 88 && output_byte == 0x5a);
    assert(esp_vision_libs_model_run(model, &input, 1, &output, 0) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(output.size_bytes == 77 && output.required_bytes == 88);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_model_run(model, &input, 1, &output, 1) == ESP_VISION_LIBS_BUSY);
    assert(output.size_bytes == 77 && output.required_bytes == 88);
    evl_context_leave(context);
    output.capacity_bytes = 0;
    model->failed = true;
    assert(esp_vision_libs_model_run(model, &input, 1, &output, 1) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    assert(output.size_bytes == 0 && output.required_bytes == 1 && output_byte == 0x5a);
    output.capacity_bytes = 1;
    output.size_bytes = 77;
    output.required_bytes = 88;
    assert(esp_vision_libs_model_run(model, &input, 1, &output, 1) == ESP_VISION_LIBS_MODEL_ERROR);
    assert(output.size_bytes == 0 && output.required_bytes == 0 && output_byte == 0x5a);
    model->failed = false;
    const uint8_t pixels[] = {23};
    const esp_vision_libs_image_view_t image = {pixels, sizeof(pixels), 1, 1, 1, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_preprocess_transform_t transform;
    std::memset(&transform, 0xa5, sizeof(transform));
    unsigned char saved_transform[sizeof(transform)];
    std::memcpy(saved_transform, &transform, sizeof(transform));
    auto bad_preprocess = preprocess;
    bad_preprocess.std[0] = 0;
    output = {&output_byte, 1, 77, 88};
    assert(esp_vision_libs_model_run_image(model, &image, &bad_preprocess, &output, 1, &transform) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(output.size_bytes == 77 && output.required_bytes == 88 && !std::memcmp(&transform, saved_transform, sizeof(transform)));
    bad_preprocess = preprocess;
    bad_preprocess.interpolation = ESP_VISION_LIBS_AREA;
    assert(esp_vision_libs_model_run_image(model, &image, &bad_preprocess, &output, 1, &transform) == ESP_VISION_LIBS_UNSUPPORTED);
    assert(output.size_bytes == 77 && output.required_bytes == 88 && !std::memcmp(&transform, saved_transform, sizeof(transform)));
    auto requested_preprocess = preprocess;
    requested_preprocess.mean[0] = 7;
    mock_image_status = mock_run_status = ESP_VISION_LIBS_OK;
    assert(esp_vision_libs_model_run_image(model, &image, &requested_preprocess, &output, 1, &transform) == ESP_VISION_LIBS_OK);
    assert(output.size_bytes == 1 && output.required_bytes == 1);
    assert(transform.source_width == 1 && transform.source_height == 1 && transform.tensor_width == 1 && transform.tensor_height == 1);
    assert(transform.resized_width == 1 && transform.resized_height == 1 && transform.inverse_x == 1 && transform.inverse_y == 1);
    assert(model->preprocess.mean[0] == preprocess.mean[0]);
    std::memset(&transform, 0xa5, sizeof(transform));
    mock_image_status = ESP_VISION_LIBS_BACKEND_ERROR;
    assert(esp_vision_libs_model_run_image(model, &image, &requested_preprocess, &output, 1, &transform) == ESP_VISION_LIBS_BACKEND_ERROR);
    assert(model->failed && output.size_bytes == 0 && output.required_bytes == 0);
    assert(!std::memcmp(&transform, saved_transform, sizeof(transform)));
    assert(model->preprocess.mean[0] == preprocess.mean[0]);
    model->failed = false;
    mock_image_status = ESP_VISION_LIBS_NO_MEMORY;
    assert(esp_vision_libs_model_run_image(model, &image, &requested_preprocess, &output, 1, &transform) == ESP_VISION_LIBS_NO_MEMORY);
    assert(!model->failed && !std::memcmp(&transform, saved_transform, sizeof(transform)));
    mock_image_status = mock_run_status = ESP_VISION_LIBS_UNSUPPORTED;
    output_byte = 0x5a;
    assert(esp_vision_libs_model_run(model, &input, 1, &output, 1) == ESP_VISION_LIBS_UNSUPPORTED);
    assert(output.size_bytes == 0 && output.required_bytes == 0 && output_byte == 0x5a);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    void *owned_output = nullptr;
    assert(evl_alloc(context, EVL_POOL_INTERNAL, sizeof(output), alignof(esp_vision_libs_tensor_buffer_t), true, &owned_output) == ESP_VISION_LIBS_OK);
    auto *aliased_output = static_cast<esp_vision_libs_tensor_buffer_t *>(owned_output);
    *aliased_output = {&output_byte, 1, 77, 88};
    evl_context_leave(context);
    assert(esp_vision_libs_model_run(model, &input, 1, aliased_output, 1) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(aliased_output->size_bytes == 77 && aliased_output->required_bytes == 88);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(evl_free(context, owned_output) == ESP_VISION_LIBS_OK);
    evl_context_leave(context);
    output = {&output_byte, 1, 77, 88};
    assert(esp_vision_libs_model_run_image(model, &image, &preprocess, &output, 0, nullptr) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(output.size_bytes == 77 && output.required_bytes == 88);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_model_run_image(model, &image, &preprocess, &output, 1, nullptr) == ESP_VISION_LIBS_BUSY);
    assert(output.size_bytes == 77 && output.required_bytes == 88);
    evl_context_leave(context);
    model->failed = true;
    output.capacity_bytes = 0;
    assert(esp_vision_libs_model_run_image(model, &image, &preprocess, &output, 1, nullptr) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    assert(output.size_bytes == 0 && output.required_bytes == 1 && output_byte == 0x5a);
    output.capacity_bytes = 1;
    assert(esp_vision_libs_model_run_image(model, &image, &preprocess, &output, 1, nullptr) == ESP_VISION_LIBS_MODEL_ERROR);
    assert(output.size_bytes == 0 && output.required_bytes == 0 && output_byte == 0x5a);
    model->failed = false;
    assert(std::strcmp(info.labels[0], "cat") == 0);
    assert(std::strcmp(info.labels[1], "\xe7\x8c\xab") == 0);
    assert(esp_vision_libs_model_unload(nullptr) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    auto saved_model = model;
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    void *owned_handle = nullptr;
    assert(evl_alloc(context, EVL_POOL_INTERNAL, sizeof(model), alignof(esp_vision_libs_model_t), true, &owned_handle) == ESP_VISION_LIBS_OK);
    *static_cast<esp_vision_libs_model_t *>(owned_handle) = nullptr;
    assert(esp_vision_libs_model_unload(&model) == ESP_VISION_LIBS_BUSY);
    assert(model == saved_model);
    evl_context_leave(context);
    assert(esp_vision_libs_model_load(context, &config, static_cast<esp_vision_libs_model_t *>(owned_handle)) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(*static_cast<esp_vision_libs_model_t *>(owned_handle) == nullptr);
    *static_cast<esp_vision_libs_model_t *>(owned_handle) = model;
    assert(esp_vision_libs_model_unload(static_cast<esp_vision_libs_model_t *>(owned_handle)) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(*static_cast<esp_vision_libs_model_t *>(owned_handle) == saved_model);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(evl_free(context, owned_handle) == ESP_VISION_LIBS_OK);
    evl_context_leave(context);
    assert(esp_vision_libs_model_unload(&model) == ESP_VISION_LIBS_OK);
    assert(model == nullptr);
    assert(esp_vision_libs_model_unload(&model) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(backend_initializations == 1);

    esp_vision_libs_model_config_t raw_config{};
    raw_config.backend = ESP_VISION_LIBS_TFLITE;
    raw_config.weights = weights_source;
    raw_config.labels = &labels_source;
    raw_config.arena_limit_bytes = 4096;
    assert(esp_vision_libs_model_load(context, &raw_config, &model) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_model_get_info(model, &info) == ESP_VISION_LIBS_OK);
    assert(info.label_count == 2 && !std::strcmp(info.labels[0], "cat"));
    static const int32_t output_shape[] = {1, 1};
    model->outputs[0].info.dtype = ESP_VISION_LIBS_I8;
    model->outputs[0].info.rank = 2;
    model->outputs[0].info.dimensions = output_shape;
    esp_vision_libs_classifier_config_t classifier{};
    classifier.profile = ESP_VISION_LIBS_CLASSIFIER_IMAGENET;
    classifier.preprocess.std[0] = classifier.preprocess.std[1] = classifier.preprocess.std[2] = 1;
    classifier.max_top_k = 1;
    esp_vision_libs_classifier_validation_info_t classifier_info{};
    assert(esp_vision_libs_classifier_validate(model, &classifier, &classifier_info) == ESP_VISION_LIBS_OK);
    assert(classifier_info.label_count == 2 && !std::strcmp(classifier_info.labels[0], "cat"));
    esp_vision_libs_classify_config_t options{0, 1, false};
    esp_vision_libs_classification_t item{};
    esp_vision_libs_classification_buffer_t classified{&item, 1, 0, 0};
    mock_image_status = mock_run_status = ESP_VISION_LIBS_OK;
    assert(esp_vision_libs_classifier_run(model, &image, &classifier, &options, &classified) == ESP_VISION_LIBS_OK);
    assert(classified.count == 1 && item.class_id == 0 && item.score == 0);
    mock_image_status = mock_run_status = ESP_VISION_LIBS_UNSUPPORTED;
    assert(esp_vision_libs_model_unload(&model) == ESP_VISION_LIBS_OK && !model);
    assert(backend_initializations == 2);
    auto invalid_raw = raw_config;
    invalid_raw.arena_limit_bytes = 0;
    assert(esp_vision_libs_model_load(context, &invalid_raw, &model) == ESP_VISION_LIBS_INVALID_ARGUMENT && !model);
    assert(backend_initializations == 2);

    missing_ports = true;
    assert(esp_vision_libs_model_load(context, &config, &model) == ESP_VISION_LIBS_MODEL_ERROR);
    assert(model == nullptr && backend_initializations == 3);
    missing_ports = false;

    /* Invalid UTF-8 must fail before the inference backend is initialized. */
    static const uint8_t invalid[][4] = {
        {0xc0, 0x80, 0, 0}, {0xed, 0xa0, 0x80, 0}, {0xf4, 0x90, 0x80, 0x80}, {0xe4, 0xbd, 0, 0}
    };
    const size_t lengths[] = {2, 3, 4, 2};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i) {
        labels_source = {ESP_VISION_LIBS_MEMORY_COPY, nullptr, invalid[i], lengths[i]};
        model = nullptr;
        assert(esp_vision_libs_model_load(context, &config, &model) == ESP_VISION_LIBS_MODEL_ERROR);
        assert(model == nullptr);
        assert(backend_initializations == 3);
    }
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK);
    assert(test_port_blocks() == 0);
    std::puts("TFLITE_LABELS_CONTRACT_PASS");
}
