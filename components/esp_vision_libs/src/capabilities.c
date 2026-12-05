/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs_context.h"

esp_vision_libs_status_t esp_vision_libs_get_version(esp_vision_libs_version_t *out)
{
    if (!out) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = (esp_vision_libs_version_t) {
        0, 1, 0
    };
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_libs_get_capabilities(esp_vision_libs_capabilities_t *out)
{
    if (!out) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = (esp_vision_libs_capabilities_t) {
        .pixel_formats = ESP_VISION_LIBS_HAS_IMAGE ? ((UINT64_C(1) << (ESP_VISION_LIBS_YVYU422 + 1)) - 1) : 0,
        .codec_decode_mask = ESP_VISION_LIBS_HAS_CODEC ? (ESP_VISION_LIBS_CAP_CODEC_JPEG | ESP_VISION_LIBS_CAP_CODEC_BMP | ESP_VISION_LIBS_CAP_CODEC_PNM | (ESP_VISION_LIBS_HAS_PNG_DECODE ? ESP_VISION_LIBS_CAP_CODEC_PNG : 0)) : 0,
        .codec_encode_mask = ESP_VISION_LIBS_HAS_CODEC ? (ESP_VISION_LIBS_CAP_CODEC_JPEG | ESP_VISION_LIBS_CAP_CODEC_BMP | ESP_VISION_LIBS_CAP_CODEC_PNM) : 0,
        .tag_families = ESP_VISION_LIBS_HAS_FEATURES ? 0x3FU : 0,
#if ESP_VISION_LIBS_HAS_INFERENCE
        .backend_mask = (ESP_VISION_LIBS_HAS_TFLITE ? ESP_VISION_LIBS_CAP_BACKEND_TFLITE : 0) | (ESP_VISION_LIBS_HAS_ESPDL ? ESP_VISION_LIBS_CAP_BACKEND_ESPDL : 0),
        .tflite_task_mask = ESP_VISION_LIBS_HAS_TFLITE ? ESP_VISION_LIBS_CAP_TASK_CLASSIFY_IMAGENET : 0,
        .espdl_task_mask = ESP_VISION_LIBS_HAS_ESPDL ? (UINT32_C(0x7f) | (ESP_VISION_LIBS_HAS_TRACKING ? ESP_VISION_LIBS_CAP_TASK_TRACK_NANOTRACK : 0)) : 0,
#endif
        .max_image_dimension = 32767,
        .borrowed_model_alignment = ESP_VISION_LIBS_HAS_INFERENCE ? 16 : 1,
    };
    return ESP_VISION_LIBS_OK;
}
