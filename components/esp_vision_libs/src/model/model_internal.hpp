/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "esp_vision_libs/model/model.h"
extern "C" {
#include "evl_resource.h"
#include "model_validation.h"
}
#include <cstddef>

struct evl_model_backend {
    virtual ~evl_model_backend() = default;
    virtual bool aliases(const void *, size_t) const
    {
        return false;
    }
    virtual esp_vision_libs_status_t initialize(struct esp_vision_libs_model *model) = 0;
    virtual esp_vision_libs_status_t run(esp_vision_libs_execution_mode_t mode) = 0;
    virtual esp_vision_libs_status_t image(struct esp_vision_libs_model *, const esp_vision_libs_image_view_t *);
#if ESP_VISION_LIBS_HAS_ESPDL
    virtual esp_vision_libs_status_t profile(esp_vision_libs_model_profile_t *, esp_vision_libs_module_profile_buffer_t *)
    {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
#endif
};
struct evl_tensor {
    esp_vision_libs_tensor_info_t info{};
    void *data = nullptr;
    int32_t exponent = 0;
};
struct evl_asset {
    const uint8_t *data = nullptr;
    size_t bytes = 0;
    void *owned = nullptr;
};
/* Task selection and asset slots are private; model loading remains task-neutral. */
typedef enum { ESP_VISION_LIBS_RAW = 0, ESP_VISION_LIBS_ESPDET = 1, ESP_VISION_LIBS_PEDESTRIAN = 2,
               ESP_VISION_LIBS_YOLO11 = 3, ESP_VISION_LIBS_POSE = 4
             } evl_task_family_t;
typedef enum {
    EVL_ASSET_WEIGHTS = 0,
    EVL_ASSET_LABELS = 1
} evl_asset_role_t;
struct evl_model_runtime_config {
    size_t arena_limit_bytes = 0;
};
struct esp_vision_libs_model {
    esp_vision_libs_context_t context = nullptr;
    evl_model_runtime_config config{};
    /* Call-scoped preprocessing, only read or changed under the context guard. */
    esp_vision_libs_preprocess_config_t preprocess{};
    esp_vision_libs_model_info_t info{};
    /* Selected under the context guard for task-specific postprocessing. */
    evl_task_family_t task_family = ESP_VISION_LIBS_RAW;
    uint8_t validated_detector_profiles = 0;
    evl_asset assets[2];
    evl_model_backend *backend = nullptr;
    void *backend_storage = nullptr;
    void *arena = nullptr;
    evl_tensor *inputs = nullptr, *outputs = nullptr;
    char *labels_storage = nullptr;
    const char **labels = nullptr;
    const void *static_labels_start = nullptr;
    size_t static_labels_bytes = 0;
    esp_vision_libs_execution_mode_t execution_mode = ESP_VISION_LIBS_EXECUTION_SINGLE_CORE;
    bool failed = false;
    bool child = false;
    bool accounting = false;
    size_t borrowed = 0;
    float inverse_x = 1, inverse_y = 1;
    int border_left = 0, border_top = 0;
    uint32_t resized_width = 0, resized_height = 0;
};

esp_vision_libs_status_t evl_model_alloc(esp_vision_libs_model_t model, size_t bytes, size_t alignment, void **out, bool persistent = true);
esp_vision_libs_status_t evl_model_ports(esp_vision_libs_model_t model, size_t inputs, size_t outputs);
esp_vision_libs_status_t evl_asset_load(esp_vision_libs_model_t model, const esp_vision_libs_asset_source_t &source, evl_asset &out, bool persistent = true);
esp_vision_libs_status_t evl_tflite_create(esp_vision_libs_model_t model);
esp_vision_libs_status_t evl_espdl_create(esp_vision_libs_model_t model);
bool evl_model_alias(esp_vision_libs_model_t model, const void *pointer, size_t bytes);
#if ESP_VISION_LIBS_HAS_ESPDL
const char *const *evl_imagenet_labels(size_t *count);
#endif
