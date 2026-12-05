/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef VISION_LIBS_S2_CLASSIFICATION_CONTRACT_H
#define VISION_LIBS_S2_CLASSIFICATION_CONTRACT_H
#include "esp_vision_libs_context.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Fixed person_detect.tflite fixture, used as a two-class classifier to test
 * API semantics rather than ImageNet or person-detection accuracy. Model bytes
 * must remain readable and 16-byte aligned throughout the call. An optional
 * GRAY8 source is sampled to 96x96 outside Libs; NULL selects a deterministic
 * grayscale fixture. The direct TFLite oracle does not call Libs internals. */
int vision_libs_s2_tflite_classification_contract(const uint8_t *model_bytes, size_t model_size,
                                                  const esp_vision_libs_image_view_t *source);
#ifdef __cplusplus
}
#endif
#endif
