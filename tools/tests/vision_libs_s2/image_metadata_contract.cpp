/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "image_metadata.hpp"
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>

int main()
{
    int32_t shape[] = {1, 2, 3, 3};
    int32_t exponent = -7, zero = 0;
    float scale = 0.5f;
    esp_vision_libs_tensor_info_t input{};
    input.dtype = ESP_VISION_LIBS_I8;
    input.rank = 4;
    input.dimensions = shape;
    input.size_bytes = 18;
    input.quantization.kind = ESP_VISION_LIBS_QUANT_POWER_OF_TWO;
    input.quantization.count = 1;
    input.quantization.exponents = &exponent;
    assert(evl_image_metadata_supported(ESP_VISION_LIBS_ESPDL, &input));
    assert(!evl_image_metadata_supported(ESP_VISION_LIBS_TFLITE, &input));
    exponent = 127;
    assert(!evl_image_metadata_supported(ESP_VISION_LIBS_ESPDL, &input));
    exponent = -126;
    assert(evl_image_metadata_supported(ESP_VISION_LIBS_ESPDL, &input));
    input.quantization.kind = ESP_VISION_LIBS_QUANT_AFFINE;
    input.quantization.scales = &scale;
    input.quantization.zero_points = &zero;
    assert(evl_image_metadata_supported(ESP_VISION_LIBS_TFLITE, &input));
    scale = NAN;
    assert(!evl_image_metadata_supported(ESP_VISION_LIBS_TFLITE, &input));
    scale = 1;
    input.quantization.count = 2;
    assert(!evl_image_metadata_supported(ESP_VISION_LIBS_TFLITE, &input));
    input.quantization = {};
    input.dtype = ESP_VISION_LIBS_F32;
    input.size_bytes = 72;
    assert(evl_image_metadata_supported(ESP_VISION_LIBS_ESPDL, &input));
    assert(evl_image_metadata_supported(ESP_VISION_LIBS_TFLITE, &input));
    input.size_bytes = 71;
    assert(!evl_image_metadata_supported(ESP_VISION_LIBS_TFLITE, &input));
    input.size_bytes = 72;
    shape[1] = 0;
    assert(!evl_image_metadata_supported(ESP_VISION_LIBS_TFLITE, &input));
    shape[1] = 2;
    shape[3] = 2;
    assert(!evl_image_metadata_supported(ESP_VISION_LIBS_TFLITE, &input));
    shape[1] = INT32_MAX;
    shape[2] = INT32_MAX;
    shape[3] = 3;
    input.size_bytes = SIZE_MAX;
    assert(!evl_image_metadata_supported(ESP_VISION_LIBS_TFLITE, &input));
    input.dimensions = nullptr;
    assert(!evl_image_metadata_supported(ESP_VISION_LIBS_TFLITE, &input));
    assert(!evl_image_metadata_supported(ESP_VISION_LIBS_TFLITE, nullptr));
    std::puts("IMAGE_METADATA_PASS");
}
