/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "detector_validation.hpp"
#include "postprocess.hpp"
extern "C" {
#include "host_port.h"
}
#include <cassert>
#include <cstdio>

class DetectorBackend final : public evl_model_backend {
public:
    unsigned runs = 0;
    esp_vision_libs_status_t status = ESP_VISION_LIBS_OK;
    esp_vision_libs_status_t initialize(esp_vision_libs_model_t) override
    {
        return ESP_VISION_LIBS_OK;
    }
    esp_vision_libs_status_t run(esp_vision_libs_execution_mode_t) override
    {
        ++runs;
        return status;
    }
};
static evl_candidate candidates[2] {};
esp_vision_libs_status_t evl_candidates(esp_vision_libs_model_t model, float, float, size_t,
                                        evl_candidate **out, size_t *count)
{
    assert(model->task_family == ESP_VISION_LIBS_ESPDET);
    candidates[0].category = 7; candidates[1].category = 9;
    *out = candidates; *count = 2;
    return ESP_VISION_LIBS_OK;
}
esp_vision_libs_detection_t evl_detection(const evl_candidate &candidate, const esp_vision_libs_image_view_t *)
{
    esp_vision_libs_detection_t result{};
    result.class_id = candidate.category;
    result.score = 0.5f;
    return result;
}
int main()
{
    test_port_reset();
    esp_vision_libs_context_config_t limits{};
    limits.persistent_internal_limit = limits.total_peak_internal_limit = 65536;
    limits.persistent_psram_limit = limits.total_peak_psram_limit = 65536;
    esp_vision_libs_context_t context = nullptr;
    assert(esp_vision_libs_context_create(&limits, &context) == ESP_VISION_LIBS_OK);
    esp_vision_libs_model model{};
    DetectorBackend backend;
    model.context = context; model.backend = &backend;
    model.info.backend = ESP_VISION_LIBS_ESPDL; model.info.can_run_image = true;
    model.info.input_count = 1; model.info.output_count = 6;
    int32_t input_shape[] = {1, 2, 2, 1}, exponent = 0;
    int8_t input_data[4] {};
    evl_tensor input{};
    input.info.dtype = ESP_VISION_LIBS_I8; input.info.rank = 4; input.info.dimensions = input_shape;
    input.info.size_bytes = sizeof(input_data); input.data = input_data;
    input.info.quantization.kind = ESP_VISION_LIBS_QUANT_POWER_OF_TWO;
    input.info.quantization.count = 1; input.info.quantization.exponents = &exponent;
    model.inputs = &input;
    evl_tensor ports[6] {}; model.outputs = ports;
    const char *names[] = {"score0", "box0", "score1", "box1", "score2", "box2"};
    int32_t dimensions[6][4];
    for (int i = 0; i < 6; ++i) {
        dimensions[i][0] = 1; dimensions[i][1] = 2; dimensions[i][2] = 2; dimensions[i][3] = i % 2 ? 4 : 1;
        auto &info = ports[i].info; info.name = names[i]; info.rank = 4; info.dimensions = dimensions[i];
        info.dtype = ESP_VISION_LIBS_I8; info.size_bytes = size_t(4 * dimensions[i][3]);
        info.quantization.kind = ESP_VISION_LIBS_QUANT_POWER_OF_TWO; info.quantization.count = 1; info.quantization.exponents = &exponent;
    }
    esp_vision_libs_detector_config_t config{};
    config.profile = ESP_VISION_LIBS_DETECTOR_ESPDET; config.max_results = 2;
    config.preprocess.interpolation = ESP_VISION_LIBS_NEAREST;
    config.preprocess.std[0] = config.preprocess.std[1] = config.preprocess.std[2] = 1;
    config.profile = ESP_VISION_LIBS_DETECTOR_PEDESTRIAN;
    assert(esp_vision_libs_espdet_prepare_workspace(&model, &config) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    config.profile = ESP_VISION_LIBS_DETECTOR_ESPDET;
    config.preprocess.interpolation = ESP_VISION_LIBS_BILINEAR;
    assert(esp_vision_libs_espdet_prepare_workspace(&model, &config) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    config.preprocess.interpolation = ESP_VISION_LIBS_NEAREST;
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_espdet_prepare_workspace(&model, &config) == ESP_VISION_LIBS_BUSY);
    evl_context_leave(context);
    test_port_disable_pool(EVL_POOL_PSRAM, true);
    assert(esp_vision_libs_espdet_prepare_workspace(&model, &config) == ESP_VISION_LIBS_NO_MEMORY);
    assert(model.validated_detector_profiles == 0);
    test_port_disable_pool(EVL_POOL_PSRAM, false);
    assert(esp_vision_libs_espdet_prepare_workspace(&model, &config) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_espdet_prepare_workspace(&model, &config) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    const size_t candidate_bytes = 3 * 2 * 2 * sizeof(evl_candidate);
    assert(evl_workspace_reserved(context, EVL_POOL_PSRAM) == candidate_bytes);
    assert(evl_workspace_available(context, EVL_POOL_PSRAM, alignof(evl_candidate)) == candidate_bytes);
    evl_context_leave(context);
    esp_vision_libs_detect_config_t options{0.5f, 0.5f, 2};
    const uint8_t pixels[] = {1, 2, 3, 4};
    const esp_vision_libs_image_view_t image = {pixels, sizeof(pixels), 2, 2, 2, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_detection_t detections[2] {};
    esp_vision_libs_detection_buffer_t result{detections, 1, 77, 88};
    alignas(esp_vision_libs_detection_t) uint8_t internal_data[sizeof(esp_vision_libs_detection_t)] {};
    ports[0].data = internal_data;
    esp_vision_libs_detection_buffer_t internal_alias{reinterpret_cast<esp_vision_libs_detection_t *>(internal_data), 1, 77, 88};
    assert(esp_vision_libs_detector_run(&model, &image, &config, &options, &internal_alias) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(internal_alias.count == 77 && internal_alias.required_count == 88 && backend.runs == 0);
    assert(esp_vision_libs_detector_validate(&model, &config) == ESP_VISION_LIBS_OK);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_detector_run(&model, &image, &config, &options, &result) == ESP_VISION_LIBS_BUSY);
    assert(result.count == 77 && result.required_count == 88 && backend.runs == 0);
    evl_context_leave(context);
    options.max_results = 3;
    assert(esp_vision_libs_detector_run(&model, &image, &config, &options, &result) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(result.count == 77 && result.required_count == 88);
    options.max_results = 2;
    assert(esp_vision_libs_detector_run(&model, &image, &config, &options, &result) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    assert(result.count == 0 && result.required_count == 2 && backend.runs == 1);
    result.capacity = 2;
    assert(esp_vision_libs_detector_run(&model, &image, &config, &options, &result) == ESP_VISION_LIBS_OK);
    assert(result.count == 2 && detections[0].class_id == 7 && detections[1].class_id == 9 && backend.runs == 2);
    assert(model.task_family == ESP_VISION_LIBS_RAW && model.preprocess.std[0] == 0);
    backend.status = ESP_VISION_LIBS_BACKEND_ERROR;
    result.count = 77; result.required_count = 88;
    assert(esp_vision_libs_detector_run(&model, &image, &config, &options, &result) == ESP_VISION_LIBS_BACKEND_ERROR);
    assert(model.failed && result.count == 0 && result.required_count == 0);
    assert(model.task_family == ESP_VISION_LIBS_RAW && model.preprocess.std[0] == 0);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK);
    assert(test_port_blocks() == 0);
    model.failed = false;
    model.validated_detector_profiles = 0;
    limits.persistent_psram_limit = limits.total_peak_psram_limit = 1;
    assert(esp_vision_libs_context_create(&limits, &context) == ESP_VISION_LIBS_OK);
    model.context = context;
    assert(esp_vision_libs_espdet_prepare_workspace(&model, &config) == ESP_VISION_LIBS_NO_MEMORY);
    assert(evl_workspace_reserved(context, EVL_POOL_PSRAM) == 0);
    assert(model.validated_detector_profiles == 0);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK);

    limits.allow_psram_fallback_to_internal = true;
    assert(esp_vision_libs_context_create(&limits, &context) == ESP_VISION_LIBS_OK);
    model.context = context;
    assert(esp_vision_libs_espdet_prepare_workspace(&model, &config) == ESP_VISION_LIBS_OK);
    esp_vision_libs_memory_info_t memory{};
    assert(esp_vision_libs_context_get_memory_info(context, &memory) == ESP_VISION_LIBS_OK);
    assert(memory.workspace_internal_reserved == candidate_bytes && memory.workspace_psram_reserved == 0);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK);
    assert(test_port_blocks() == 0);
    std::puts("DETECTOR_API_PASS");
}
