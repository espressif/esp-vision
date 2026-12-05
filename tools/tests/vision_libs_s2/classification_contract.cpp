/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "classification_contract.h"
#include "esp_vision_libs/task/classification.h"
#include "system_heap_contract.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/schema/schema_generated.h"
#include "flatbuffers/verifier.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

#define CHECK(c) do { if (!(c)) { std::printf("S2_CLASSIFY_FAIL %s:%d %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
#define OK(c) do { const int64_t started = esp_timer_get_time(); const auto status = (c); if (status != ESP_VISION_LIBS_OK) { std::printf("S2_CLASSIFY_STATUS line=%d status=%d\n", __LINE__, int(status)); } CHECK(status == ESP_VISION_LIBS_OK); s2_test_after_call(#c, started); } while (0)

namespace {
constexpr size_t kWidth = 96, kHeight = 96, kPixels = kWidth * kHeight;
constexpr size_t kStride = kWidth + 7, kArena = 1024 * 1024;
struct HeapFree {
    void operator()(uint8_t *p) const
    {
        heap_caps_free(p);
    }
};
using Bytes = std::unique_ptr<uint8_t, HeapFree>;
static Bytes storage(size_t bytes)
{
    return Bytes(static_cast<uint8_t *>(heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
}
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

/* Only the five operators present in the pinned asset are registered. This
 * does not reuse Libs' resolver, preprocessing or postprocessing implementation.
 * Asset SHA256: 808cfdfc0cf3a6fa6f6fa26bfa379ea97c16d5db7334637766e39c3408502e9d. */
static int direct_oracle(const uint8_t *bytes, size_t length, const uint8_t *gray,
                         int8_t expected[2], float scores[2])
{
    flatbuffers::Verifier verifier(bytes, length);
    CHECK(tflite::VerifyModelBuffer(verifier));
    auto arena = storage(kArena);
    CHECK(arena);
    tflite::MicroMutableOpResolver<5> resolver;
    CHECK(resolver.AddAveragePool2D() == kTfLiteOk);
    CHECK(resolver.AddConv2D() == kTfLiteOk);
    CHECK(resolver.AddDepthwiseConv2D() == kTfLiteOk);
    CHECK(resolver.AddReshape() == kTfLiteOk);
    CHECK(resolver.AddSoftmax() == kTfLiteOk);
    tflite::MicroInterpreter interpreter(tflite::GetModel(bytes), resolver, arena.get(), kArena);
    CHECK(interpreter.AllocateTensors() == kTfLiteOk);
    CHECK(interpreter.inputs_size() == 1 && interpreter.outputs_size() == 1);
    const auto *input = interpreter.input(0);
    CHECK(input && input->type == kTfLiteInt8 && input->bytes == kPixels && input->dims->size == 4);
    CHECK(input->dims->data[0] == 1 && input->dims->data[1] == 96 && input->dims->data[2] == 96 && input->dims->data[3] == 1);
    CHECK(input->params.zero_point == -1 && input->params.scale == 0.007843137718737125f);
    for (size_t i = 0; i < kPixels; ++i) {
        interpreter.input(0)->data.int8[i] = int8_t(int(gray[i]) - 128);
    }
    const int64_t started = esp_timer_get_time();
    CHECK(interpreter.Invoke() == kTfLiteOk);
    s2_test_after_call("direct_person_interpreter", started);
    const auto *output = interpreter.output(0);
    CHECK(output && output->type == kTfLiteInt8 && output->bytes == 2);
    CHECK(output->params.scale == 1.0f / 256.0f && output->params.zero_point == -128);
    for (size_t i = 0; i < 2; ++i) {
        expected[i] = output->data.int8[i];
        scores[i] = (int(expected[i]) + 128) / 256.0f;
    }
    std::printf("S2_CLASSIFY_ORACLE raw=%d,%d scores=%.9g,%.9g\n", int(expected[0]), int(expected[1]), double(scores[0]), double(scores[1]));
    return 0;
}
}

extern "C" int vision_libs_s2_tflite_classification_contract(const uint8_t *bytes, size_t length,
                                                             const esp_vision_libs_image_view_t *source)
{
    CHECK(bytes && length == 300568 && reinterpret_cast<uintptr_t>(bytes) % 16 == 0);
    if (source) {
        CHECK(source->data && source->format == ESP_VISION_LIBS_GRAY8 && source->width && source->height);
        CHECK(source->stride_bytes >= source->width && source->size_bytes >= size_t(source->height - 1) * source->stride_bytes + source->width);
    }
    const uint32_t original_hash = hash_bytes(bytes, length);
    CHECK(original_hash == 0x20a1f252U);
    auto gray = storage(kPixels), padded = storage(kStride * kHeight), raw_input = storage(kPixels);
    CHECK(gray && padded && raw_input);
    std::memset(padded.get(), 0x5a, kStride * kHeight);
    for (size_t y = 0; y < kHeight; ++y) {
        for (size_t x = 0; x < kWidth; ++x) {
            const uint8_t pixel = source ? static_cast<const uint8_t *>(source->data)[(y * source->height / kHeight) * source->stride_bytes + x * source->width / kWidth] :
                                  uint8_t((x * 17 + y * 29 + ((x / 12) ^ (y / 12)) * 47) & 255);
            gray.get()[y * kWidth + x] = pixel;
            padded.get()[y * kStride + x] = pixel;
            raw_input.get()[y * kWidth + x] = pixel ^ 0x80;
        }
    }
    int8_t expected[2] {};
    float scores[2] {};
    CHECK(direct_oracle(bytes, length, gray.get(), expected, scores) == 0);
    s2_system_heap system_before;
    CHECK(s2_stable_system_heap(&system_before));

    LibsOwner owner;
    esp_vision_libs_context_config_t context_config{};
    context_config.workspace_psram_bytes = 32768;
    context_config.persistent_internal_limit = 131072;
    context_config.total_peak_internal_limit = 262144;
    context_config.persistent_psram_limit = 2 * kArena;
    context_config.total_peak_psram_limit = 3 * kArena;
    OK(esp_vision_libs_context_create(&context_config, &owner.context));
    esp_vision_libs_memory_info_t initial{};
    OK(esp_vision_libs_context_get_memory_info(owner.context, &initial));
    /* CRLF plus final LF exercise label parsing and copied metadata lifetime. */
    char labels[] = "no person\r\nperson\n";
    esp_vision_libs_asset_source_t labels_source{ESP_VISION_LIBS_MEMORY_COPY, nullptr, labels, sizeof(labels) - 1};
    esp_vision_libs_model_config_t config{};
    config.backend = ESP_VISION_LIBS_TFLITE;
    config.weights = {ESP_VISION_LIBS_MEMORY_BORROW, nullptr, bytes, length};
    config.labels = &labels_source; config.arena_limit_bytes = kArena;
    esp_vision_libs_classifier_config_t task{};
    task.profile = ESP_VISION_LIBS_CLASSIFIER_IMAGENET; task.max_top_k = 2;
    for (size_t i = 0; i < 3; ++i) {
        task.preprocess.mean[i] = 127; task.preprocess.std[i] = 127.5f;
    }
    task.preprocess.interpolation = ESP_VISION_LIBS_NEAREST;
    OK(esp_vision_libs_model_load(owner.context, &config, &owner.model));
    std::memset(labels, 'x', sizeof(labels) - 1);
    esp_vision_libs_model_info_t info{};
    OK(esp_vision_libs_model_get_info(owner.model, &info));
    CHECK(info.can_run_image && info.input_count == 1 && info.output_count == 1 && info.label_count == 2);
    CHECK(!std::strcmp(info.labels[0], "no person") && !std::strcmp(info.labels[1], "person"));
    const char *stable_label = info.labels[1];
    esp_vision_libs_tensor_info_t input_info{}, output_info{};
    OK(esp_vision_libs_model_get_tensor_info(owner.model, ESP_VISION_LIBS_INPUT, 0, &input_info));
    OK(esp_vision_libs_model_get_tensor_info(owner.model, ESP_VISION_LIBS_OUTPUT, 0, &output_info));
    CHECK(input_info.dtype == ESP_VISION_LIBS_I8 && input_info.size_bytes == kPixels);
    CHECK(output_info.dtype == ESP_VISION_LIBS_I8 && output_info.size_bytes == 2);
    CHECK(output_info.quantization.kind == ESP_VISION_LIBS_QUANT_AFFINE && output_info.quantization.count == 1);
    CHECK(output_info.quantization.scales[0] == 1.0f / 256.0f && output_info.quantization.zero_points[0] == -128);

    uint8_t raw_storage[4] = {0x35, 0, 0, 0x79};
    esp_vision_libs_tensor_view_t input{raw_input.get(), kPixels};
    esp_vision_libs_tensor_buffer_t output{raw_storage + 1, 2, 0, 0};
    for (int run = 0; run < 2; ++run) {
        OK(esp_vision_libs_model_run(owner.model, &input, 1, &output, 1));
        CHECK(output.size_bytes == 2 && output.required_bytes == 2 && !std::memcmp(raw_storage + 1, expected, 2));
        CHECK(raw_storage[0] == 0x35 && raw_storage[3] == 0x79);
    }
    const esp_vision_libs_image_view_t image{padded.get(), kStride * kHeight, kWidth, kHeight, kStride, ESP_VISION_LIBS_GRAY8};
    OK(esp_vision_libs_model_run_image(owner.model, &image, &task.preprocess, &output, 1, nullptr));
    CHECK(output.size_bytes == 2 && !std::memcmp(raw_storage + 1, expected, 2));
    for (size_t y = 0; y < kHeight; ++y) {
        for (size_t x = kWidth; x < kStride; ++x) {
            CHECK(padded.get()[y * kStride + x] == 0x5a);
        }
    }

    const int first = scores[1] > scores[0] ? 1 : 0, second = 1 - first;
    esp_vision_libs_classification_t values[2] {};
    esp_vision_libs_classification_buffer_t classifications{values, 2, 0, 0};
    esp_vision_libs_classify_config_t classify{0, 2, false};
    OK(esp_vision_libs_classifier_run(owner.model, &image, &task, &classify, &classifications));
    CHECK(classifications.count == 2 && classifications.required_count == 2);
    CHECK(values[0].class_id == first && values[1].class_id == second && values[0].score == scores[first] && values[1].score == scores[second]);
    std::printf("S2_CLASSIFY_TOP2 first=%d score=%.9g second=%d score=%.9g\n", first, double(values[0].score), second, double(values[1].score));

    classify.top_k = 1;
    OK(esp_vision_libs_classifier_run(owner.model, &image, &task, &classify, &classifications));
    CHECK(classifications.count == 1 && classifications.required_count == 1 && values[0].class_id == first && values[0].score == scores[first]);
    classify.top_k = 2;
    classify.score_threshold = scores[first];
    OK(esp_vision_libs_classifier_run(owner.model, &image, &task, &classify, &classifications));
    CHECK(classifications.count == (scores[0] == scores[1] ? 2u : 1u) && values[0].score == scores[first]);
    classify.score_threshold = std::nextafter(scores[first], INFINITY);
    OK(esp_vision_libs_classifier_run(owner.model, &image, &task, &classify, &classifications));
    CHECK(classifications.count == 0 && classifications.required_count == 0);

    classify.score_threshold = 0;
    classify.softmax = true;
    OK(esp_vision_libs_classifier_run(owner.model, &image, &task, &classify, &classifications));
    const double denominator = 1.0 + std::exp(double(scores[second] - scores[first]));
    const float softmax_first = float(1.0 / denominator), softmax_second = float(std::exp(double(scores[second] - scores[first])) / denominator);
    CHECK(classifications.count == 2 && values[0].class_id == first && values[1].class_id == second);
    CHECK(values[0].score == softmax_first && values[1].score == softmax_second);

    classifications.capacity = 1;
    values[0] = {-99, -99};
    CHECK(esp_vision_libs_classifier_run(owner.model, &image, &task, &classify, &classifications) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    s2_test_after_call("classify_small_output", esp_timer_get_time());
    CHECK(classifications.count == 0 && classifications.required_count == 2 && values[0].class_id == -99 && values[0].score == -99);
    classifications.items = nullptr;
    classifications.capacity = 0;
    CHECK(esp_vision_libs_classifier_run(owner.model, &image, &task, &classify, &classifications) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    s2_test_after_call("classify_zero_output", esp_timer_get_time());
    CHECK(classifications.count == 0 && classifications.required_count == 2);
    OK(esp_vision_libs_model_get_info(owner.model, &info));
    CHECK(info.labels[1] == stable_label && !std::strcmp(stable_label, "person"));
    CHECK(hash_bytes(bytes, length) == original_hash);
    OK(esp_vision_libs_model_unload(&owner.model));
    owner.model = nullptr;
    esp_vision_libs_memory_info_t final{};
    OK(esp_vision_libs_context_get_memory_info(owner.context, &final));
    CHECK(final.owned_internal_current == initial.owned_internal_current && final.owned_psram_current == initial.owned_psram_current);
    CHECK(final.borrowed_asset_bytes == 0 && final.model_arena_bytes == 0);
    OK(esp_vision_libs_context_destroy(&owner.context));
    owner.context = nullptr;
    CHECK(s2_check_system_heap(system_before));
    std::puts("VISION_LIBS_S2_CLASSIFICATION_PASS");
    return 0;
}
