/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/task/classification.h
 * @brief Caller-configured classification.
 * @details Functions require ESP_VISION_LIBS_HAS_INFERENCE. Validate an IMAGENET task profile
 *     against an existing model, then pass the same compatible configuration to run. Validation
 *     creates no task handle. Labels returned by validation remain borrowed until model unload.
 */
#ifndef ESP_VISION_LIBS_TASK_CLASSIFICATION_H
#define ESP_VISION_LIBS_TASK_CLASSIFICATION_H

#include "esp_vision_libs/model/model.h"
#include "esp_vision_libs/task/results.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ESP_VISION_LIBS_CLASSIFIER_INVALID = 0,
    ESP_VISION_LIBS_CLASSIFIER_IMAGENET = 1
} esp_vision_libs_classifier_profile_t;

typedef struct {
    esp_vision_libs_classifier_profile_t profile;
    esp_vision_libs_preprocess_config_t preprocess;
    size_t max_top_k;
} esp_vision_libs_classifier_config_t;

typedef struct {
    const char *const *labels;
    size_t label_count;
} esp_vision_libs_classifier_validation_info_t;

#if ESP_VISION_LIBS_HAS_INFERENCE
/**
 * @brief Validate a classifier configuration against the loaded model.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] info Optional validation information; NULL skips publication. Metadata pointers
 *     remain borrowed from the model.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_classifier_validate(
    esp_vision_libs_model_t model,
    const esp_vision_libs_classifier_config_t *config,
    esp_vision_libs_classifier_validation_info_t *info);

/**
 * @brief Preprocess and classify an image with caller-owned task settings.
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
esp_vision_libs_status_t esp_vision_libs_classifier_run(
    esp_vision_libs_model_t model,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_classifier_config_t *config,
    const esp_vision_libs_classify_config_t *options,
    esp_vision_libs_classification_buffer_t *out);

#endif
#ifdef __cplusplus
}
#endif
#endif /* ESP_VISION_LIBS_TASK_CLASSIFICATION_H */
