/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "detector_validation.hpp"
#include <cassert>
#include <cstdio>

int main()
{
    esp_vision_libs_model model{};
    model.info.backend = ESP_VISION_LIBS_ESPDL;
    model.info.can_run_image = true;
    model.info.output_count = 6;
    evl_tensor ports[6] {};
    model.outputs = ports;
    const char *names[] = {"score0", "box0", "score1", "box1", "score2", "box2"};
    int32_t dimensions[6][4];
    int32_t exponent = -8;
    for (int i = 0; i < 6; ++i) {
        dimensions[i][0] = 1; dimensions[i][1] = 2; dimensions[i][2] = 3; dimensions[i][3] = i % 2 ? 4 : 2;
        auto &info = ports[i].info;
        info.name = names[i]; info.rank = 4; info.dimensions = dimensions[i];
        info.dtype = ESP_VISION_LIBS_I8; info.size_bytes = size_t(6 * dimensions[i][3]);
        info.quantization.kind = ESP_VISION_LIBS_QUANT_POWER_OF_TWO;
        info.quantization.count = 1; info.quantization.exponents = &exponent;
    }
    assert(evl_detector_metadata(&model, ESP_VISION_LIBS_DETECTOR_ESPDET) == ESP_VISION_LIBS_OK);
    assert(evl_detector_metadata(&model, ESP_VISION_LIBS_DETECTOR_YOLO11) == ESP_VISION_LIBS_MODEL_ERROR);
    const char *pico_names[] = {"bbox0", "bbox1", "bbox2"};
    for (int i = 1; i < 6; i += 2) {
        dimensions[i][3] = 64;
        ports[i].info.size_bytes = 6 * 64;
    }
    assert(evl_detector_metadata(&model, ESP_VISION_LIBS_DETECTOR_YOLO11) == ESP_VISION_LIBS_OK);
    for (int i = 1; i < 6; i += 2) {
        dimensions[i][3] = 32;
        ports[i].info.size_bytes = 6 * 32;
        ports[i].info.name = pico_names[i / 2];
    }
    assert(evl_detector_metadata(&model, ESP_VISION_LIBS_DETECTOR_PEDESTRIAN) == ESP_VISION_LIBS_OK);
    for (int i = 1; i < 6; i += 2) {
        dimensions[i][3] = 4;
        ports[i].info.size_bytes = 6 * 4;
        ports[i].info.name = names[i];
    }
    ports[1].info.name = "wrong";
    assert(evl_detector_metadata(&model, ESP_VISION_LIBS_DETECTOR_ESPDET) == ESP_VISION_LIBS_MODEL_ERROR);
    ports[1].info.name = names[1];
    ports[2].info.size_bytes--;
    assert(evl_detector_metadata(&model, ESP_VISION_LIBS_DETECTOR_ESPDET) == ESP_VISION_LIBS_MODEL_ERROR);
    ports[2].info.size_bytes++;
    dimensions[2][1] = 0;
    assert(evl_detector_metadata(&model, ESP_VISION_LIBS_DETECTOR_ESPDET) == ESP_VISION_LIBS_MODEL_ERROR);
    dimensions[2][1] = 2;
    exponent = 127;
    assert(evl_detector_metadata(&model, ESP_VISION_LIBS_DETECTOR_ESPDET) == ESP_VISION_LIBS_MODEL_ERROR);
    exponent = -8;
    model.info.backend = ESP_VISION_LIBS_TFLITE;
    assert(evl_detector_metadata(&model, ESP_VISION_LIBS_DETECTOR_ESPDET) == ESP_VISION_LIBS_UNSUPPORTED);
    std::puts("DETECTOR_METADATA_PASS");
}
