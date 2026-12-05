/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/model/tensor.h
 * @brief Tensor metadata and quantization.
 * @details Types are always declared. Tensor names, dimensions and quantization arrays returned by
 *     metadata getters are borrowed until model unload. size_bytes is the native tensor span. NONE
 *     has no quantization; AFFINE uses scales and zero_points; POWER_OF_TWO uses exponents. count=1
 *     is per-tensor; multiple entries describe an axis. Raw output retains native dtype and
 *     quantization.
 */
#ifndef ESP_VISION_LIBS_MODEL_TENSOR_H
#define ESP_VISION_LIBS_MODEL_TENSOR_H

#include "esp_vision_libs_context.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ESP_VISION_LIBS_F32 = 0,
    ESP_VISION_LIBS_I8 = 1,
    ESP_VISION_LIBS_U8 = 2,
    ESP_VISION_LIBS_I16 = 3,
    ESP_VISION_LIBS_U16 = 4,
    ESP_VISION_LIBS_I32 = 5
} esp_vision_libs_dtype_t;

typedef enum {
    ESP_VISION_LIBS_QUANT_NONE = 0,
    ESP_VISION_LIBS_QUANT_AFFINE = 1,
    ESP_VISION_LIBS_QUANT_POWER_OF_TWO = 2
} esp_vision_libs_quant_kind_t;

typedef enum {
    ESP_VISION_LIBS_INPUT = 0,
    ESP_VISION_LIBS_OUTPUT = 1
} esp_vision_libs_tensor_direction_t;

/** @brief Borrowed quantization arrays: AFFINE uses scales/zero_points, POWER_OF_TWO uses exponents. count=1 denotes per-tensor quantization. */
typedef struct {
    esp_vision_libs_quant_kind_t kind;
    int32_t axis;
    size_t count;
    const float *scales;
    const int32_t *zero_points;
    const int32_t *exponents;
} esp_vision_libs_quantization_t;

/** @brief Immutable native tensor metadata borrowed until model unload; dimensions has rank entries and size_bytes is the tensor byte span. */
typedef struct {
    const char *name;
    esp_vision_libs_dtype_t dtype;
    uint32_t rank;
    const int32_t *dimensions;
    size_t size_bytes;
    esp_vision_libs_quantization_t quantization;
} esp_vision_libs_tensor_info_t;

#ifdef __cplusplus
}
#endif
#endif /* ESP_VISION_LIBS_MODEL_TENSOR_H */
