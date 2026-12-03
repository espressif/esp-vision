/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "model_contract.h"
#include "esp_vision_libs/image/transform.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/math.h"
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/statistics.h"
#include "esp_vision_libs/model/model.h"
#include "esp_vision_libs/task/classification.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("S2_MODEL_FAIL %s:%d %s\n", __FILE__, __LINE__, #condition); \
        return 1; \
    } \
} while (0)
#define OK(expression) do { esp_vision_libs_status_t check_status = (expression); if (check_status != ESP_VISION_LIBS_OK) { printf("S2_STATUS %s:%d status=%d\n", __FILE__, __LINE__, (int)check_status); } CHECK(check_status == ESP_VISION_LIBS_OK); } while (0)

/* Golden raw values were derived from the fixed asset's three quantized fully
 * connected layers using integer accumulation, high-multiply requantization,
 * signed rounding division and ReLU bounds. No Libs execution generated them.
 * Model SHA-256: b8ba5f16b2427f043058c4ee9d22558dc31a7f162a0e2f053712118088d524dc. */
static const int8_t inputs[] = {-128, -96, -64, -32, 0, 32, 64, 96, 127};
static const int8_t expected[] = {4, 89, 127, 91, 5, -81, -128, -73, -9};

static esp_vision_libs_model_config_t sine_configuration(esp_vision_libs_asset_source_t asset)
{
    esp_vision_libs_model_config_t config = {0};
    config.backend = ESP_VISION_LIBS_TFLITE;
    config.weights = asset;
    config.arena_limit_bytes = 32768;
    return config;
}

int vision_libs_s2_sine_contract(const uint8_t *model_bytes, size_t model_size)
{
    CHECK(model_bytes && model_size == 2488);
    esp_vision_libs_context_config_t context_config = {0};
    context_config.persistent_internal_limit = 131072;
    context_config.total_peak_internal_limit = 262144;
    context_config.persistent_psram_limit = 1048576;
    context_config.total_peak_psram_limit = 1048576;
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&context_config, &context));
    esp_vision_libs_memory_info_t initial = {0};
    OK(esp_vision_libs_context_get_memory_info(context, &initial));
    esp_vision_libs_asset_source_t asset = {ESP_VISION_LIBS_MEMORY_BORROW, NULL, model_bytes, model_size};
    esp_vision_libs_model_config_t config = sine_configuration(asset);
    esp_vision_libs_model_t model = NULL;
    OK(esp_vision_libs_model_load(context, &config, &model));
    CHECK(model != NULL);
    CHECK(esp_vision_libs_model_supports_execution_mode(ESP_VISION_LIBS_TFLITE, ESP_VISION_LIBS_EXECUTION_SINGLE_CORE));
    CHECK(!esp_vision_libs_model_supports_execution_mode(ESP_VISION_LIBS_TFLITE, ESP_VISION_LIBS_EXECUTION_AUTO));
    esp_vision_libs_execution_mode_t mode = ESP_VISION_LIBS_EXECUTION_AUTO;
    OK(esp_vision_libs_model_get_execution_mode(model, &mode));
    CHECK(mode == ESP_VISION_LIBS_EXECUTION_SINGLE_CORE);
    CHECK(esp_vision_libs_model_set_execution_mode(model, ESP_VISION_LIBS_EXECUTION_AUTO) == ESP_VISION_LIBS_UNSUPPORTED);
    CHECK(esp_vision_libs_model_set_execution_mode(model, (esp_vision_libs_execution_mode_t) 2) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    OK(esp_vision_libs_model_get_execution_mode(model, &mode));
    CHECK(mode == ESP_VISION_LIBS_EXECUTION_SINGLE_CORE);
    OK(esp_vision_libs_model_set_execution_mode(model, ESP_VISION_LIBS_EXECUTION_SINGLE_CORE));
    CHECK(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_BUSY);
    esp_vision_libs_memory_info_t loaded = {0};
    OK(esp_vision_libs_context_get_memory_info(context, &loaded));
    CHECK(loaded.borrowed_asset_bytes == model_size);
    esp_vision_libs_model_info_t info = {0};
    OK(esp_vision_libs_model_get_info(model, &info));
    CHECK(info.backend == ESP_VISION_LIBS_TFLITE);
    CHECK(info.input_count == 1 && info.output_count == 1 && info.weights_size_bytes == model_size);
    CHECK(info.arena_bytes > 0 && info.arena_bytes <= config.arena_limit_bytes);
    esp_vision_libs_tensor_info_t input_info = {0}, output_info = {0};
    OK(esp_vision_libs_model_get_tensor_info(model, ESP_VISION_LIBS_INPUT, 0, &input_info));
    OK(esp_vision_libs_model_get_tensor_info(model, ESP_VISION_LIBS_OUTPUT, 0, &output_info));
    CHECK(input_info.dtype == ESP_VISION_LIBS_I8 && output_info.dtype == ESP_VISION_LIBS_I8);
    CHECK(input_info.size_bytes == 1 && output_info.size_bytes == 1);
    CHECK(input_info.rank == 2 && input_info.dimensions[0] == 1 && input_info.dimensions[1] == 1);
    CHECK(output_info.rank == 2 && output_info.dimensions[0] == 1 && output_info.dimensions[1] == 1);
    CHECK(input_info.quantization.kind == ESP_VISION_LIBS_QUANT_AFFINE && input_info.quantization.count == 1);
    CHECK(output_info.quantization.kind == ESP_VISION_LIBS_QUANT_AFFINE && output_info.quantization.count == 1);
    CHECK(input_info.quantization.zero_points[0] == -128 && output_info.quantization.zero_points[0] == 4);
    CHECK(fabsf(input_info.quantization.scales[0] - 0.024573976173996925f) < 0.00000001f);
    CHECK(fabsf(output_info.quantization.scales[0] - 0.008472034707665443f) < 0.00000001f);
    for (size_t i = 0; i < sizeof(inputs); ++i) {
        int8_t output[3] = {71, 72, 73};
        esp_vision_libs_tensor_view_t in = {inputs + i, 1};
        esp_vision_libs_tensor_buffer_t out = {output + 1, 1, 0, 0};
        OK(esp_vision_libs_model_run(model, &in, 1, &out, 1));
        printf("S2_SINE input=%d output=%d expected=%d\n", inputs[i], output[1], expected[i]);
        CHECK(output[1] == expected[i] && output[0] == 71 && output[2] == 73);
        CHECK(out.size_bytes == 1 && out.required_bytes == 1);
        out.capacity_bytes = 0;
        CHECK(esp_vision_libs_model_run(model, &in, 1, &out, 1) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
        CHECK(out.size_bytes == 0 && out.required_bytes == 1);
    }
    int8_t aliased = 0;
    esp_vision_libs_tensor_view_t in = {&aliased, 1};
    esp_vision_libs_tensor_buffer_t out = {&aliased, 1, 0, 0};
    CHECK(esp_vision_libs_model_run(model, &in, 1, &out, 1) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(aliased == 0);
    OK(esp_vision_libs_model_unload(&model));
    esp_vision_libs_memory_info_t after = {0};
    OK(esp_vision_libs_context_get_memory_info(context, &after));
    CHECK(after.owned_internal_current == initial.owned_internal_current);
    CHECK(after.owned_psram_current == initial.owned_psram_current && after.borrowed_asset_bytes == 0);

    /* COPY must detach from the caller's weights and nested configuration. */
    uint8_t mutable_weights[2488];
    memcpy(mutable_weights, model_bytes, model_size);
    config.weights.kind = ESP_VISION_LIBS_MEMORY_COPY;
    config.weights.data = mutable_weights;
    OK(esp_vision_libs_model_load(context, &config, &model));
    memset(mutable_weights, 0, sizeof(mutable_weights));
    int8_t copied_input = -96, copied_output = 0;
    in = (esp_vision_libs_tensor_view_t) {
        &copied_input, 1
    };
    out = (esp_vision_libs_tensor_buffer_t) {
        &copied_output, 1, 0, 0
    };
    OK(esp_vision_libs_model_run(model, &in, 1, &out, 1));
    CHECK(copied_output == 89);
    OK(esp_vision_libs_context_get_memory_info(context, &loaded));
    CHECK(loaded.borrowed_asset_bytes == 0);
    OK(esp_vision_libs_model_unload(&model));
    config.weights.data = model_bytes;
    config.arena_limit_bytes = 1;
    model = NULL;
    CHECK(esp_vision_libs_model_load(context, &config, &model) == ESP_VISION_LIBS_NO_MEMORY);
    CHECK(model == NULL);
    OK(esp_vision_libs_context_get_memory_info(context, &after));
    CHECK(after.owned_internal_current == initial.owned_internal_current);
    CHECK(after.owned_psram_current == initial.owned_psram_current);
    config.arena_limit_bytes = 32768;

    /* A failed load must not publish a handle or retain owned asset storage. */
    const uint8_t malformed[] = {0, 1, 2, 3, 4, 5, 6, 7};
    config.weights.kind = ESP_VISION_LIBS_MEMORY_COPY;
    config.weights.data = malformed;
    config.weights.size_bytes = sizeof(malformed);
    model = NULL;
    CHECK(esp_vision_libs_model_load(context, &config, &model) == ESP_VISION_LIBS_MODEL_ERROR);
    CHECK(model == NULL);
    OK(esp_vision_libs_context_get_memory_info(context, &after));
    CHECK(after.owned_internal_current == initial.owned_internal_current);
    CHECK(after.owned_psram_current == initial.owned_psram_current);
    /* Invalid labels must be rejected before publishing a model. Cover an
     * overlong sequence, surrogate, out-of-range scalar and embedded NUL. */
    const uint8_t invalid_utf8[][4] = {{0xc0, 0xaf, 0x0a, 0}, {0xed, 0xa0, 0x80, 0x0a},
        {0xf4, 0x90, 0x80, 0x80}, {'a', 0, 'b', 0x0a}
    };
    const size_t invalid_sizes[] = {3, 4, 4, 4};
    esp_vision_libs_asset_source_t labels = {ESP_VISION_LIBS_MEMORY_COPY, NULL, NULL, 0};
    config.weights = asset;
    config.labels = &labels;
    for (size_t i = 0; i < 4; ++i) {
        labels.data = invalid_utf8[i];
        labels.size_bytes = invalid_sizes[i];
        model = NULL;
        CHECK(esp_vision_libs_model_load(context, &config, &model) == ESP_VISION_LIBS_MODEL_ERROR);
        CHECK(model == NULL);
        OK(esp_vision_libs_context_get_memory_info(context, &after));
        CHECK(after.owned_internal_current == initial.owned_internal_current);
        CHECK(after.owned_psram_current == initial.owned_psram_current && after.borrowed_asset_bytes == 0);
    }
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_SINE_PASS");
    return 0;
}

/* Classification oracle decodes the actual raw tensor using public metadata
 * and independently computes scalar softmax and rank. This validates typed
 * adaptation on a real model without treating its prediction as ground truth. */
int vision_libs_s2_classification_contract(const esp_vision_libs_model_config_t *config,
                                           const esp_vision_libs_image_view_t *image,
                                           const esp_vision_libs_preprocess_config_t *preprocess)
{
    CHECK(config && image && preprocess);
    esp_vision_libs_context_config_t limits = {0};
    limits.workspace_internal_bytes = 65536;
    limits.workspace_psram_bytes = 2 * 1024 * 1024;
    limits.persistent_internal_limit = 262144;
    limits.persistent_psram_limit = 4 * 1024 * 1024;
    limits.total_peak_internal_limit = 524288;
    limits.total_peak_psram_limit = 8 * 1024 * 1024;
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&limits, &context));
    esp_vision_libs_model_t model = NULL;
    OK(esp_vision_libs_model_load(context, config, &model));
    esp_vision_libs_tensor_info_t tensor = {0};
    OK(esp_vision_libs_model_get_tensor_info(model, ESP_VISION_LIBS_OUTPUT, 0, &tensor));
    CHECK(tensor.dtype == ESP_VISION_LIBS_I8 && tensor.size_bytes > 0 && tensor.size_bytes <= 1000);
    int8_t values[1000];
    esp_vision_libs_tensor_buffer_t raw = {values, sizeof(values), 0, 0};
    OK(esp_vision_libs_model_run_image(model, image, preprocess, &raw, 1, NULL));
    CHECK(raw.size_bytes == tensor.size_bytes);
    double logits[1000];
    double maximum = -INFINITY;
    for (size_t i = 0; i < tensor.size_bytes; ++i) {
        if (tensor.quantization.kind == ESP_VISION_LIBS_QUANT_AFFINE) {
            CHECK(tensor.quantization.count == 1);
            logits[i] = (values[i] - tensor.quantization.zero_points[0]) * (double)tensor.quantization.scales[0];
        } else {
            CHECK(tensor.quantization.kind == ESP_VISION_LIBS_QUANT_POWER_OF_TWO && tensor.quantization.count == 1);
            logits[i] = ldexp((double)values[i], tensor.quantization.exponents[0]);
        }
        if (logits[i] > maximum) {
            maximum = logits[i];
        }
    }
    double sum = 0;
    for (size_t i = 0; i < tensor.size_bytes; ++i) {
        logits[i] = exp(logits[i] - maximum);
        sum += logits[i];
    }
    const size_t top_k = tensor.size_bytes < 5 ? tensor.size_bytes : 5;
    esp_vision_libs_classifier_config_t task = {ESP_VISION_LIBS_CLASSIFIER_IMAGENET, *preprocess, top_k};
    esp_vision_libs_classification_t values_out[5];
    esp_vision_libs_classification_buffer_t output = {values_out, 5, 0, 0};
    const esp_vision_libs_classify_config_t classify = {0.0f, top_k, true};
    OK(esp_vision_libs_classifier_run(model, image, &task, &classify, &output));
    CHECK(output.count == top_k && output.required_count == top_k);
    for (size_t rank = 0; rank < top_k; ++rank) {
        size_t best = 0;
        for (size_t i = 1; i < tensor.size_bytes; ++i) {
            if (logits[i] > logits[best]) {
                best = i;
            }
        }
        CHECK(values_out[rank].class_id == (int32_t)best);
        CHECK(fabs(values_out[rank].score - logits[best] / sum) < 0.000001);
        logits[best] = -1;
    }
    output.items = NULL; output.capacity = 0;
    CHECK(esp_vision_libs_classifier_run(model, image, &task, &classify, &output) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(output.count == 0 && output.required_count == top_k);
    OK(esp_vision_libs_model_unload(&model));
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_CLASSIFY_PASS");
    return 0;
}
