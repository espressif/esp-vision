/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef VISION_LIBS_S2_MODEL_CONTRACT_H
#define VISION_LIBS_S2_MODEL_CONTRACT_H
#include <stddef.h>
#include <stdint.h>
#include "esp_vision_libs/model/model.h"
#ifdef __cplusplus
extern "C" {
#endif
int vision_libs_s2_sine_contract(const uint8_t *model_bytes, size_t model_size);
int vision_libs_s2_classification_contract(const esp_vision_libs_model_config_t *config,
                                           const esp_vision_libs_image_view_t *image,
                                           const esp_vision_libs_preprocess_config_t *preprocess);
#ifdef __cplusplus
}
#endif
#endif
