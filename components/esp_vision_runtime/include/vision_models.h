/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file vision_models.h
 * @brief Configuration and operations for the built-in Libs model adapters.
 */
#pragma once
#include "esp_vision_runtime_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ESP_VISION_MODEL_ESPDET,
    ESP_VISION_MODEL_PEDESTRIAN,
    ESP_VISION_MODEL_YOLO11,
    ESP_VISION_MODEL_POSE,
    ESP_VISION_MODEL_IMAGENET,
    ESP_VISION_MODEL_ESPDL,
    ESP_VISION_MODEL_NANOTRACK,
    ESP_VISION_MODEL_TFLITE,
    ESP_VISION_MODEL_OCR_DET,
    ESP_VISION_MODEL_OCR_REC,
} esp_vision_model_family_t;

// Optional paired admission hooks around fopen/read/fclose. The application
// owns the context until the model is unregistered; hooks run on the worker.
// NULL hooks select ordinary read-only stdio on the application's mounted VFS.
typedef struct {
    esp_vision_run_status_t (*begin)(const char *path, void *context);
    bool (*finish)(const char *path, void *context);
    void *context;
} esp_vision_model_io_t;

// Configurations are value objects. Paths are copied at registration; changing
// files requires unloading and loading again. NanoTrack uses template/search/
// head in that order, other families use paths[0]. The template is init-only.
typedef struct {
    esp_vision_model_family_t family;
    char paths[3][256];
    char dictionary[256];
    float mean[3], std[3];
    bool rgb_swap, letterbox, softmax;
    uint8_t pad[3];
    esp_vision_model_io_t io;
} esp_vision_model_config_t;

/**
 * @brief Initialize a built-in model configuration with family-specific defaults.
 *
 * This overwrites the entire configuration. Set the required asset paths and
 * any overrides before registering the model.
 *
 * @param[out] config Required configuration to initialize.
 * @param[in] family Built-in model family.
 */
void esp_vision_model_config_init(esp_vision_model_config_t *config, esp_vision_model_family_t family);

/**
 * @brief Get the operations table for built-in models backed by Libs.
 *
 * Pass the table to esp_vision_runtime_register_model() with an initialized
 * esp_vision_model_config_t. Enable the appropriate Libs backend for the
 * selected family. Tensor results begin with count descriptors, followed by
 * aligned data. Descriptor offsets are relative to output.data and dtype
 * uses the b/B/h/H/i/f character codes.
 *
 * @return Read-only operations table with static lifetime.
 */
const esp_vision_model_operations_t *esp_vision_model_operations(void);

#ifdef __cplusplus
}
#endif
