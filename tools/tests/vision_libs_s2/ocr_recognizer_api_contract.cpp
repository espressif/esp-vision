/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_vision_libs/task/ocr.h"
#include "model_internal.hpp"
extern "C" {
#include "host_port.h"
}
#include <cassert>
#include <cstdio>
#include <cstring>

class RecognitionBackend final : public evl_model_backend {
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
    limits.workspace_psram_bytes = 4096; limits.persistent_psram_limit = limits.total_peak_psram_limit = 8192;
    esp_vision_libs_context_t context = nullptr;
    assert(esp_vision_libs_context_create(&limits, &context) == ESP_VISION_LIBS_OK);
    esp_vision_libs_model model{}; RecognitionBackend backend;
    model.context = context; model.backend = &backend; model.info.backend = ESP_VISION_LIBS_ESPDL;
    model.info.can_run_image = true; model.info.input_count = model.info.output_count = 1;
    int32_t input_shape[] = {1, 2, 2, 1}, output_shape[] = {1, 4, 3}, exponent = -2;
    int8_t input_data[4] {}, logits[] = {0, 10, 0, 10, 0, 0, 0, 0, 10, 0, 0, 10};
    evl_tensor input{}, output{};
    input.info.dtype = output.info.dtype = ESP_VISION_LIBS_I8; input.info.rank = 4; output.info.rank = 3;
    input.info.dimensions = input_shape; output.info.dimensions = output_shape;
    input.info.size_bytes = sizeof(input_data); input.data = input_data;
    output.info.size_bytes = sizeof(logits); output.data = logits;
    int32_t input_exponent = 0;
    input.info.quantization.kind = ESP_VISION_LIBS_QUANT_POWER_OF_TWO; input.info.quantization.count = 1;
    input.info.quantization.exponents = &input_exponent;
    output.info.quantization.kind = ESP_VISION_LIBS_QUANT_POWER_OF_TWO; output.info.quantization.count = 1;
    output.info.quantization.exponents = &exponent; model.inputs = &input; model.outputs = &output;
    uint8_t dictionary[] = {0, 0, 0, 0, 'A', 0, 0, 0, 'B', 0, 0, 0, 'C', 0, 0, 0};
    esp_vision_libs_ocr_recognizer_config_t config{}; config.input.profile = ESP_VISION_LIBS_OCR_RECOGNIZE_CTC;
    config.input.preprocess.std[0] = config.input.preprocess.std[1] = config.input.preprocess.std[2] = 1;
    config.dictionary = {dictionary, sizeof(dictionary)}; config.max_text_bytes = 8;
    assert(esp_vision_libs_ocr_recognizer_validate(&model, &config) == ESP_VISION_LIBS_OK);
    dictionary[14] = 'X';
    assert(esp_vision_libs_ocr_recognizer_validate(&model, &config) == ESP_VISION_LIBS_MODEL_ERROR);
    const uint8_t pixels[4] {}; const esp_vision_libs_image_view_t image{pixels, sizeof(pixels), 2, 2, 2, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_ocr_recognize_config_t options{0, 8};
    esp_vision_libs_ocr_text_t out{}; out.score = 77;
    uint8_t bytes[8]; std::memset(bytes, 55, sizeof(bytes));
    esp_vision_libs_bytes_buffer_t text{bytes, 0, 77, 88};
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_ocr_recognizer_run(&model, &image, &config, &options, &out, &text) == ESP_VISION_LIBS_BUSY);
    assert(out.score == 77 && text.size_bytes == 77 && text.required_bytes == 88); evl_context_leave(context);
    assert(esp_vision_libs_ocr_recognizer_run(&model, &image, &config, &options, &out, &text) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    assert(out.score == 0 && text.size_bytes == 0 && text.required_bytes == 2 && bytes[0] == 55);
    text.capacity_bytes = sizeof(bytes);
    assert(esp_vision_libs_ocr_recognizer_run(&model, &image, &config, &options, &out, &text) == ESP_VISION_LIBS_OK);
    assert(text.size_bytes == 2 && text.required_bytes == 2 && bytes[0] == 'A' && bytes[1] == 'B' && out.text.length == 2);
    dictionary[14] = 0;
    dictionary[6] = 'X'; options.score_threshold = 1; text.capacity_bytes = 0; bytes[0] = 55;
    assert(esp_vision_libs_ocr_recognizer_run(&model, &image, &config, &options, &out, &text) == ESP_VISION_LIBS_MODEL_ERROR);
    assert(!model.failed && text.required_bytes == 0 && out.score == 0 && bytes[0] == 55);
    dictionary[6] = 0;
    int8_t raw[12] {}; esp_vision_libs_tensor_buffer_t buffer{raw, 0, 77, 88};
    assert(esp_vision_libs_ocr_recognizer_run_raw(&model, &image, &config.input, &buffer, 1) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    assert(buffer.size_bytes == 0 && buffer.required_bytes == sizeof(logits));
    buffer.capacity_bytes = sizeof(raw);
    assert(esp_vision_libs_ocr_recognizer_run_raw(&model, &image, &config.input, &buffer, 1) == ESP_VISION_LIBS_OK);
    assert(buffer.size_bytes == sizeof(logits) && !std::memcmp(raw, logits, sizeof(raw)));
    const uint8_t square_pixels[] = {0, 32, 64, 96};
    const esp_vision_libs_image_view_t square{square_pixels, sizeof(square_pixels), 2, 2, 2, ESP_VISION_LIBS_GRAY8};
    assert(esp_vision_libs_ocr_recognizer_run_raw(&model, &square, &config.input, &buffer, 1) == ESP_VISION_LIBS_OK);
    assert(input_data[0] == 0 && input_data[1] == 32 && input_data[2] == 64 && input_data[3] == 96);
    const uint8_t vertical_pixels[] = {0, 32, 64, 96, 128, 160};
    const esp_vision_libs_image_view_t vertical{vertical_pixels, sizeof(vertical_pixels), 2, 3, 2, ESP_VISION_LIBS_GRAY8};
    assert(esp_vision_libs_ocr_recognizer_run_raw(&model, &vertical, &config.input, &buffer, 1) == ESP_VISION_LIBS_OK);
    assert(input_data[0] == 127 && input_data[1] == 64 && input_data[2] == 127 && input_data[3] == 127);
    // A second 320x48 RGB565 frame cannot fit in this 4 KiB workspace.
    // Odd starts and padded rows must preserve the exact prepared input.
    static int8_t prepared[48][320][3];
    static uint8_t packed[48][643];
    input_shape[1] = 48;
    input_shape[2] = 320;
    input_shape[3] = 3;
    input.data = prepared;
    input.info.size_bytes = sizeof(prepared);
    for (auto &row : packed) {
        for (unsigned x = 0; x < 320; ++x) {
            row[1 + x * 2] = 0;
            row[2 + x * 2] = x % 2 ? 0xf8 : 0;
        }
    }
    const esp_vision_libs_image_view_t line{packed[0] + 1, sizeof(packed) - 1, 320, 48, 643, ESP_VISION_LIBS_RGB565_LE};
    assert(esp_vision_libs_ocr_recognizer_run_raw(&model, &line, &config.input, &buffer, 1) == ESP_VISION_LIBS_OK);
    for (auto &row : prepared) {
        for (unsigned x = 0; x < 320; ++x) {
            assert(row[x][0] == (x % 2 ? 127 : 0) && !row[x][1] && !row[x][2]);
        }
    }
    assert(model.preprocess.std[0] == 0);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK && test_port_blocks() == 0);
    std::puts("OCR_RECOGNIZER_API_PASS");
}
