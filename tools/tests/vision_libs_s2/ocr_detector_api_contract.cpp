/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_vision_libs/task/ocr.h"
#include "model_internal.hpp"
#include "ocr_kernel.h"
extern "C" {
#include "host_port.h"
}
#include <cassert>
#include <cstdio>
#include <cstring>

class OcrBackend final : public evl_model_backend {
public:
    unsigned runs = 0;
    esp_vision_libs_status_t initialize(esp_vision_libs_model_t) override
    {
        return ESP_VISION_LIBS_OK;
    }
    esp_vision_libs_status_t run(esp_vision_libs_execution_mode_t) override
    {
        ++runs;
        return ESP_VISION_LIBS_OK;
    }
};
int main()
{
    test_port_reset();
    esp_vision_libs_context_config_t limits{};
    limits.persistent_internal_limit = limits.total_peak_internal_limit = 65536;
    limits.workspace_psram_bytes = 65536;
    limits.persistent_psram_limit = limits.total_peak_psram_limit = 131072;
    esp_vision_libs_context_t context = nullptr;
    assert(esp_vision_libs_context_create(&limits, &context) == ESP_VISION_LIBS_OK);
    esp_vision_libs_model model{}; OcrBackend backend;
    model.context = context; model.backend = &backend; model.info.backend = ESP_VISION_LIBS_ESPDL;
    model.info.can_run_image = true; model.info.input_count = model.info.output_count = 1;
    int32_t shape[] = {1, 5, 5, 1}, exponent = -7;
    int8_t input_data[25] {}, output_data[25]; std::memset(output_data, 127, sizeof(output_data));
    evl_tensor input{}, output{};
    input.info.dtype = output.info.dtype = ESP_VISION_LIBS_I8;
    input.info.rank = output.info.rank = 4; input.info.dimensions = output.info.dimensions = shape;
    input.info.size_bytes = output.info.size_bytes = 25; input.data = input_data; output.data = output_data;
    input.info.quantization.kind = output.info.quantization.kind = ESP_VISION_LIBS_QUANT_POWER_OF_TWO;
    input.info.quantization.count = output.info.quantization.count = 1;
    input.info.quantization.exponents = output.info.quantization.exponents = &exponent;
    model.inputs = &input; model.outputs = &output;
    esp_vision_libs_ocr_detector_config_t config{}; config.profile = ESP_VISION_LIBS_OCR_DETECT_DB; config.max_results = 2;
    config.preprocess.std[0] = config.preprocess.std[1] = config.preprocess.std[2] = 1;
    assert(esp_vision_libs_ocr_detector_validate(&model, &config) == ESP_VISION_LIBS_OK);
    size_t scratch = 17; assert(!evl_ocr_scratch_size_checked(UINT32_MAX, &scratch) && scratch == 17);
    output.info.size_bytes = 24;
    assert(esp_vision_libs_ocr_detector_validate(&model, &config) == ESP_VISION_LIBS_MODEL_ERROR);
    output.info.size_bytes = 25;
    shape[1] = 65536; shape[2] = 65536;
    assert(esp_vision_libs_ocr_detector_validate(&model, &config) == ESP_VISION_LIBS_MODEL_ERROR);
    shape[1] = shape[2] = 5;
    output.info.dtype = ESP_VISION_LIBS_U8;
    assert(esp_vision_libs_ocr_detector_validate(&model, &config) == ESP_VISION_LIBS_UNSUPPORTED);
    output.info.dtype = ESP_VISION_LIBS_I8;
    exponent = 126;
    assert(esp_vision_libs_ocr_detector_validate(&model, &config) == ESP_VISION_LIBS_MODEL_ERROR);
    exponent = -7;
    const uint8_t pixels[25] {};
    const esp_vision_libs_image_view_t image{pixels, sizeof(pixels), 5, 5, 5, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_ocr_detect_config_t options{0.5f, 0.5f, 1.0f, 2};
    esp_vision_libs_ocr_region_t regions[2] {}; regions[0].score = 77;
    esp_vision_libs_ocr_region_buffer_t out{regions, 0, 88, 99};
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_ocr_detector_run(&model, &image, &config, &options, &out) == ESP_VISION_LIBS_BUSY);
    assert(out.count == 88 && out.required_count == 99); evl_context_leave(context);
    options.expansion = 0;
    assert(esp_vision_libs_ocr_detector_run(&model, &image, &config, &options, &out) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(out.count == 88 && out.required_count == 99 && backend.runs == 0);
    options.expansion = 1;
    assert(esp_vision_libs_ocr_detector_run(&model, &image, &config, &options, &out) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    assert(out.count == 0 && out.required_count == 1 && regions[0].score == 77);
    out.capacity = 2;
    assert(esp_vision_libs_ocr_detector_run(&model, &image, &config, &options, &out) == ESP_VISION_LIBS_OK);
    assert(out.count == 1 && out.required_count == 1 && regions[0].score > 0.9f && regions[0].box.width == 5 && regions[0].box.height == 5);
    assert(model.preprocess.std[0] == 0);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK && test_port_blocks() == 0);
    std::puts("OCR_DETECTOR_API_PASS");
}
