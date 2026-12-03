/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once
#include "esp_vision_libs/model/model.h"
#include <cmath>
#include <cstdint>

/* Metadata-only image eligibility; never dereferences pixel or tensor data. */
static inline bool evl_image_metadata_supported(esp_vision_libs_backend_t backend,
                                                const esp_vision_libs_tensor_info_t *input)
{
    if (!input || input->rank != 4 || !input->dimensions || input->dimensions[0] != 1 ||
            input->dimensions[1] <= 0 || input->dimensions[2] <= 0 ||
            (input->dimensions[3] != 1 && input->dimensions[3] != 3)) {
        return false;
    }
    size_t element_size;
    switch (input->dtype) {
    case ESP_VISION_LIBS_F32:
        element_size = 4;
        break;
    case ESP_VISION_LIBS_I8:
    case ESP_VISION_LIBS_U8:
        element_size = 1;
        break;
    case ESP_VISION_LIBS_I16:
        element_size = 2;
        break;
    default:
        return false;
    }
    size_t bytes = element_size;
    for (unsigned i = 1; i < 4; ++i) {
        const size_t dimension = static_cast<size_t>(input->dimensions[i]);
        if (dimension > SIZE_MAX / bytes) {
            return false;
        }
        bytes *= dimension;
    }
    if (input->size_bytes != bytes) {
        return false;
    }
    const auto &q = input->quantization;
    if (backend == ESP_VISION_LIBS_ESPDL) {
        if (input->dtype == ESP_VISION_LIBS_F32) {
            return q.kind == ESP_VISION_LIBS_QUANT_NONE && q.count == 0;
        }
        return q.kind == ESP_VISION_LIBS_QUANT_POWER_OF_TWO && q.count == 1 && q.exponents &&
               q.exponents[0] >= -126 && q.exponents[0] <= 126;
    }
    if (backend != ESP_VISION_LIBS_TFLITE) {
        return false;
    }
    if (q.kind == ESP_VISION_LIBS_QUANT_NONE) {
        return q.count == 0;
    }
    return q.kind == ESP_VISION_LIBS_QUANT_AFFINE && q.count == 1 && q.scales && q.zero_points &&
           std::isfinite(q.scales[0]) && q.scales[0] > 0;
}
