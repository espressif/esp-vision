/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef VISION_LIBS_S2_ESPDL_CLASSIFICATION_CONTRACT_H
#define VISION_LIBS_S2_ESPDL_CLASSIFICATION_CONTRACT_H
#include "esp_vision_libs_context.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Official ESP-DL v3.3.13 P4 MobileNetV2, with an RGB565 image. This compares
 * Libs against an independent direct-backend execution, not class accuracy. */
int vision_libs_s2_espdl_classification_contract(const uint8_t *model_bytes, size_t model_size,
                                                 const esp_vision_libs_image_view_t *image);
#ifdef __cplusplus
}
#endif
#endif
