/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "espdl_classification_contract.h"
#include "esp_vision_libs/task/classification.h"
#include "system_heap_contract.h"
#include "dl_model_base.hpp"
#include "dl_image_preprocessor.hpp"
#include "imagenet_category_name.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

#define CHECK(c) do { if (!(c)) { std::printf("S2_IMAGENET_FAIL %s:%d %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
#define OK(c) do { const int64_t started = esp_timer_get_time(); const auto status = (c); if (status != ESP_VISION_LIBS_OK) { std::printf("S2_IMAGENET_STATUS line=%d status=%d\n", __LINE__, int(status)); } CHECK(status == ESP_VISION_LIBS_OK); s2_test_after_call(#c, started); } while (0)

namespace {
struct LibsOwner {
    esp_vision_libs_context_t context = nullptr;
    esp_vision_libs_model_t model = nullptr;
    ~LibsOwner()
    {
        if (model) {
            esp_vision_libs_model_unload(&model);
        }
        if (context) {
            esp_vision_libs_context_destroy(&context);
        }
    }
};
static uint32_t hash_bytes(const void *data, size_t bytes)
{
    uint32_t hash = 2166136261U;
    const auto *p = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < bytes; ++i) {
        hash = (hash ^ p[i]) * 16777619U;
    }
    return hash;
}
static float value(dl::TensorBase *tensor, size_t index)
{
    auto *data = tensor;
    if (tensor->dtype == dl::DATA_TYPE_FLOAT) {
        return data->get_element_ptr<float>()[index];
    }
    const int raw = tensor->dtype == dl::DATA_TYPE_INT8 ? data->get_element_ptr<int8_t>()[index] : data->get_element_ptr<int16_t>()[index];
    return std::ldexp(float(raw), tensor->get_exponent());
}
struct Oracle {
    std::vector<uint8_t> image_input, image_output, raw_input, raw_output;
    std::vector<float> logits, probabilities;
    std::vector<size_t> order;
};
static int direct_oracle(const uint8_t *bytes, const esp_vision_libs_image_view_t *image, Oracle &out)
{
    std::vector<uint16_t> packed(size_t(image->width) * image->height);
    for (size_t y = 0; y < image->height; ++y) {
        std::memcpy(packed.data() + y * image->width, static_cast<const uint8_t *>(image->data) + y * image->stride_bytes, image->width * 2);
    }
    dl::Model reference(reinterpret_cast<const char *>(bytes), fbs::MODEL_LOCATION_IN_FLASH_RODATA);
    CHECK(reference.get_inputs().size() == 1 && reference.get_outputs().size() == 1);
    auto *input = reference.get_input(), *output = reference.get_output();
    CHECK(input && output && input->get_element_ptr() && output->get_element_ptr());
    CHECK(input->shape == std::vector<int>({1, 224, 224, 3}));
    CHECK(output->get_size() == 1000 && !output->exponent.is_per_channel());
    CHECK(output->dtype == dl::DATA_TYPE_FLOAT || output->dtype == dl::DATA_TYPE_INT8 || output->dtype == dl::DATA_TYPE_INT16);
    dl::image::ImagePreprocessor preprocess(&reference, {123.675f, 116.28f, 103.53f}, {58.395f, 57.12f, 57.375f});
    dl::image::img_t native{packed.data(), uint16_t(image->width), uint16_t(image->height), dl::image::DL_IMAGE_PIX_TYPE_RGB565LE};
    preprocess.preprocess(native);
    const auto *input_data = static_cast<const uint8_t *>(input->get_element_ptr());
    out.image_input.assign(input_data, input_data + input->get_bytes());
    const int64_t image_started = esp_timer_get_time();
    reference.run();
    s2_test_after_call("direct_imagenet_image", image_started);
    const auto *output_data = static_cast<const uint8_t *>(output->get_element_ptr());
    out.image_output.assign(output_data, output_data + output->get_bytes());
    out.logits.resize(1000); out.probabilities.resize(1000); out.order.resize(1000);
    float maximum = -std::numeric_limits<float>::infinity();
    for (size_t i = 0; i < 1000; ++i) {
        out.logits[i] = value(output, i);
        CHECK(std::isfinite(out.logits[i]));
        maximum = std::max(maximum, out.logits[i]);
        out.order[i] = i;
    }
    double denominator = 0;
    for (float logit : out.logits) {
        denominator += std::exp(double(logit - maximum));
    }
    for (size_t i = 0; i < 1000; ++i) {
        out.probabilities[i] = float(std::exp(double(out.logits[i] - maximum)) / denominator);
    }
    std::sort(out.order.begin(), out.order.end(), [&](size_t a, size_t b) {
        return out.logits[a] > out.logits[b] || (out.logits[a] == out.logits[b] && a < b);
    });
    out.raw_input.resize(input->get_bytes());
    for (size_t i = 0; i < out.raw_input.size(); ++i) {
        out.raw_input[i] = uint8_t((i * 37 + 19) & 255);
    }
    std::memcpy(input->get_element_ptr(), out.raw_input.data(), out.raw_input.size());
    const int64_t raw_started = esp_timer_get_time();
    reference.run();
    s2_test_after_call("direct_imagenet_raw", raw_started);
    out.raw_output.assign(output_data, output_data + output->get_bytes());
    return 0;
}
}

extern "C" int vision_libs_s2_espdl_classification_contract(const uint8_t *bytes, size_t length,
                                                            const esp_vision_libs_image_view_t *image)
{
    CHECK(bytes && length == 3899216 && reinterpret_cast<uintptr_t>(bytes) % 16 == 0);
    CHECK(image && image->data && image->format == ESP_VISION_LIBS_RGB565_LE && image->width && image->height && image->width <= UINT16_MAX && image->height <= UINT16_MAX);
    CHECK(image->stride_bytes >= image->width * 2 && image->size_bytes >= size_t(image->height - 1) * image->stride_bytes + image->width * 2);
    const uint32_t original_hash = hash_bytes(bytes, length);
    CHECK(original_hash == 0x8c2e8cd9U);
    Oracle oracle;
    CHECK(direct_oracle(bytes, image, oracle) == 0);
    std::vector<uint8_t> actual(oracle.raw_output.size());
    s2_system_heap system_before;
    CHECK(s2_stable_system_heap(&system_before));
    LibsOwner owner;
    esp_vision_libs_context_config_t cc{};
    cc.workspace_psram_bytes = 262144;
    cc.persistent_internal_limit = 131072; cc.total_peak_internal_limit = 262144;
    cc.persistent_psram_limit = 12 * 1024 * 1024; cc.total_peak_psram_limit = 16 * 1024 * 1024;
    OK(esp_vision_libs_context_create(&cc, &owner.context));
    esp_vision_libs_memory_info_t initial{};
    OK(esp_vision_libs_context_get_memory_info(owner.context, &initial));
    esp_vision_libs_model_config_t config{};
    config.backend = ESP_VISION_LIBS_ESPDL;
    config.weights = {ESP_VISION_LIBS_MEMORY_BORROW, nullptr, bytes, length};
    config.arena_limit_bytes = 8 * 1024 * 1024;
    esp_vision_libs_classifier_config_t task{};
    task.profile = ESP_VISION_LIBS_CLASSIFIER_IMAGENET; task.max_top_k = 5;
    task.preprocess.mean[0] = 123.675f; task.preprocess.mean[1] = 116.28f; task.preprocess.mean[2] = 103.53f;
    task.preprocess.std[0] = 58.395f; task.preprocess.std[1] = 57.12f; task.preprocess.std[2] = 57.375f;
    task.preprocess.interpolation = ESP_VISION_LIBS_NEAREST;
    OK(esp_vision_libs_model_load(owner.context, &config, &owner.model));
    esp_vision_libs_model_info_t info{};
    OK(esp_vision_libs_model_get_info(owner.model, &info));
    CHECK(info.backend == ESP_VISION_LIBS_ESPDL && info.can_run_image && info.label_count == 0);
    esp_vision_libs_classifier_validation_info_t validation{};
    OK(esp_vision_libs_classifier_validate(owner.model, &task, &validation));
    CHECK(validation.label_count == 1000);
    for (size_t i = 0; i < 1000; ++i) {
        CHECK(validation.labels[i] && !std::strcmp(validation.labels[i], imagenet_cat_names[i]));
    }
    const char *stable_label = validation.labels[oracle.order[0]];
    esp_vision_libs_tensor_view_t input{oracle.raw_input.data(), oracle.raw_input.size()};
    esp_vision_libs_tensor_buffer_t output{actual.data(), actual.size(), 0, 0};
    OK(esp_vision_libs_model_run(owner.model, &input, 1, &output, 1));
    CHECK(output.size_bytes == actual.size() && actual == oracle.raw_output);
    input = {oracle.image_input.data(), oracle.image_input.size()};
    OK(esp_vision_libs_model_run(owner.model, &input, 1, &output, 1));
    CHECK(actual == oracle.image_output);
    OK(esp_vision_libs_model_run_image(owner.model, image, &task.preprocess, &output, 1, nullptr));
    CHECK(actual == oracle.image_output);
    std::printf("S2_IMAGENET_TENSORS raw_hash=%08lx image_hash=%08lx bytes=%zu exact=1\n", static_cast<unsigned long>(hash_bytes(oracle.raw_output.data(), oracle.raw_output.size())), static_cast<unsigned long>(hash_bytes(actual.data(), actual.size())), actual.size());

    esp_vision_libs_classification_t values[5] {};
    esp_vision_libs_classification_buffer_t results{values, 5, 0, 0};
    for (bool softmax : {
                false, true
            }) {
        esp_vision_libs_classify_config_t classify{-std::numeric_limits<float>::max(), 5, softmax};
        OK(esp_vision_libs_classifier_run(owner.model, image, &task, &classify, &results));
        CHECK(results.count == 5 && results.required_count == 5);
        for (size_t i = 0; i < 5; ++i) {
            const size_t index = oracle.order[i]; const float expected = softmax ? oracle.probabilities[index] : oracle.logits[index];
            CHECK(values[i].class_id == int32_t(index) && values[i].score == expected);
        }
        classify.score_threshold = std::nextafter(values[0].score, INFINITY);
        OK(esp_vision_libs_classifier_run(owner.model, image, &task, &classify, &results));
        CHECK(results.count == 0 && results.required_count == 0);
    }
    esp_vision_libs_classify_config_t classify{-std::numeric_limits<float>::max(), 5, true};
    results.capacity = 1; values[0] = {-1, -1};
    const int64_t capacity_started = esp_timer_get_time();
    CHECK(esp_vision_libs_classifier_run(owner.model, image, &task, &classify, &results) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    s2_test_after_call("imagenet_capacity", capacity_started);
    CHECK(results.count == 0 && results.required_count == 5 && values[0].class_id == -1 && values[0].score == -1);
    OK(esp_vision_libs_model_get_info(owner.model, &info));
    OK(esp_vision_libs_classifier_validate(owner.model, &task, &validation));
    CHECK(!info.labels && validation.labels[oracle.order[0]] == stable_label && hash_bytes(bytes, length) == original_hash);
    OK(esp_vision_libs_model_unload(&owner.model)); owner.model = nullptr;
    esp_vision_libs_memory_info_t final{};
    OK(esp_vision_libs_context_get_memory_info(owner.context, &final));
    CHECK(final.owned_internal_current == initial.owned_internal_current && final.owned_psram_current == initial.owned_psram_current);
    CHECK(final.borrowed_asset_bytes == 0 && final.model_arena_bytes == 0);
    OK(esp_vision_libs_context_destroy(&owner.context)); owner.context = nullptr;
    CHECK(s2_check_system_heap(system_before));
    // Float formatting can initialize the C library's persistent conversion
    // cache. Emit diagnostics after the zero-drift assertion so logging does
    // not become part of the model lifecycle measurement.
    for (bool softmax : {
                false, true
            }) {
        for (size_t i = 0; i < 5; ++i) {
            const size_t index = oracle.order[i];
            const float expected = softmax ? oracle.probabilities[index] : oracle.logits[index];
            std::printf("S2_IMAGENET_TOP5 softmax=%d rank=%zu class=%zu score=%.9g label=%s\n", int(softmax), i, index, double(expected), imagenet_cat_names[index]);
        }
    }
    std::puts("VISION_LIBS_S2_ESPDL_CLASSIFICATION_PASS");
    return 0;
}
