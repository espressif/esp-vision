/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/task/detection.h
 * @brief Caller-configured object detection.
 * @details Functions require ESP_VISION_LIBS_HAS_ESPDL. Supported profiles are ESPDET, PEDESTRIAN
 *     and YOLO11 with compatible model tensors. Task configuration sets preprocessing and a result
 *     bound; per-call options set score/NMS thresholds and limits. No task object owns the caller
 *     configuration.
 */
#ifndef ESP_VISION_LIBS_TASK_DETECTION_H
#define ESP_VISION_LIBS_TASK_DETECTION_H

#include "esp_vision_libs/model/model.h"
#include "esp_vision_libs/task/results.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ESP_VISION_LIBS_DETECTOR_INVALID = 0,
    ESP_VISION_LIBS_DETECTOR_ESPDET = 1,
    ESP_VISION_LIBS_DETECTOR_PEDESTRIAN = 2,
    ESP_VISION_LIBS_DETECTOR_YOLO11 = 3
} esp_vision_libs_detector_profile_t;

typedef struct {
    esp_vision_libs_detector_profile_t profile;
    esp_vision_libs_preprocess_config_t preprocess;
    size_t max_results;
} esp_vision_libs_detector_config_t;

#if ESP_VISION_LIBS_HAS_ESPDL
/**
 * @brief Validate an ESPDET, pedestrian or YOLO11 detector profile.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_detector_validate(
    esp_vision_libs_model_t model,
    const esp_vision_libs_detector_config_t *config);

/**
 * @brief Prepare workspace for a loaded ESPDET model using nearest-neighbor preprocessing.
 * @param[in] model Live model in a context with an empty PSRAM workspace slot. Use a dedicated
 *     context for this model and serialize model and context destruction with this call.
 * @param[in] config Borrowed ESPDET detector configuration. Use the same preprocessing
 *     configuration for detection. The function does not retain this pointer.
 * @return ESP_VISION_LIBS_OK after one successful preparation. The context owns the workspace
 *     until destruction and applies its existing allocator limits and fallback policy.
 *     ESP_VISION_LIBS_BUSY indicates an occupied context. ESP_VISION_LIBS_INVALID_ARGUMENT
 *     indicates invalid arguments, a mismatched profile or a previously reserved slot.
 *     ESP_VISION_LIBS_MODEL_ERROR indicates invalid model metadata or a failed model.
 *     ESP_VISION_LIBS_NO_MEMORY indicates insufficient budget or a failed allocation.
 *     ESP_VISION_LIBS_UNSUPPORTED indicates an incompatible model backend or input.
 *     Failure leaves the workspace unchanged. The reservation is capped at 1 MiB and
 *     custom models may need a larger caller-configured workspace for some inputs.
 */
esp_vision_libs_status_t esp_vision_libs_espdet_prepare_workspace(
    esp_vision_libs_model_t model, const esp_vision_libs_detector_config_t *config);

/**
 * @brief Preprocess, detect and export source-image detection boxes.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in] options Required per-call thresholds and result limits; no persistent task object is created.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_detector_run(
    esp_vision_libs_model_t model,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_detector_config_t *config,
    const esp_vision_libs_detect_config_t *options,
    esp_vision_libs_detection_buffer_t *out);

#endif
#ifdef __cplusplus
}
#endif
#endif /* ESP_VISION_LIBS_TASK_DETECTION_H */
