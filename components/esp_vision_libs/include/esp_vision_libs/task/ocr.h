/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/task/ocr.h
 * @brief Text detection and recognition.
 * @details Functions require ESP_VISION_LIBS_HAS_ESPDL. Detection uses DB; recognition uses CTC.
 *     The text recognizer borrows dictionary bytes in its configuration for each call; a dictionary
 *     is not a model label asset. Raw recognition returns native tensor bytes without a dictionary.
 *     Text offsets refer to the companion caller-owned byte buffer, without implicit NUL
 *     termination.
 */
#ifndef ESP_VISION_LIBS_TASK_OCR_H
#define ESP_VISION_LIBS_TASK_OCR_H

#include "esp_vision_libs/model/model.h"
#include "esp_vision_libs/task/results.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ESP_VISION_LIBS_OCR_DETECT_INVALID = 0,
    ESP_VISION_LIBS_OCR_DETECT_DB = 1
} esp_vision_libs_ocr_detector_profile_t;

typedef struct {
    esp_vision_libs_ocr_detector_profile_t profile;
    esp_vision_libs_preprocess_config_t preprocess;
    size_t max_results;
} esp_vision_libs_ocr_detector_config_t;

typedef enum {
    ESP_VISION_LIBS_OCR_RECOGNIZE_INVALID = 0,
    ESP_VISION_LIBS_OCR_RECOGNIZE_CTC = 1
} esp_vision_libs_ocr_recognizer_profile_t;

typedef struct {
    esp_vision_libs_ocr_recognizer_profile_t profile;
    esp_vision_libs_preprocess_config_t preprocess;
} esp_vision_libs_ocr_recognizer_raw_config_t;

typedef struct {
    esp_vision_libs_ocr_recognizer_raw_config_t input;
    esp_vision_libs_bytes_view_t dictionary;
    size_t max_text_bytes;
} esp_vision_libs_ocr_recognizer_config_t;

#if ESP_VISION_LIBS_HAS_ESPDL
/**
 * @brief Validate a DB text-region detector configuration.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_ocr_detector_validate(
    esp_vision_libs_model_t model,
    const esp_vision_libs_ocr_detector_config_t *config);

/**
 * @brief Detect text regions and map their coordinates to the source image.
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
esp_vision_libs_status_t esp_vision_libs_ocr_detector_run(
    esp_vision_libs_model_t model,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_ocr_detector_config_t *config,
    const esp_vision_libs_ocr_detect_config_t *options,
    esp_vision_libs_ocr_region_buffer_t *out);

/**
 * @brief Validate a CTC recognizer and its borrowed dictionary bytes.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_ocr_recognizer_validate(
    esp_vision_libs_model_t model,
    const esp_vision_libs_ocr_recognizer_config_t *config);

/**
 * @brief Recognize text into a caller-owned byte buffer without an implicit NUL.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in] options Required per-call thresholds and result limits; no persistent task object is created.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @param[in,out] text Caller-owned output byte buffer; out references its offsets and lengths,
 *     without an added NUL.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_ocr_recognizer_run(
    esp_vision_libs_model_t model,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_ocr_recognizer_config_t *config,
    const esp_vision_libs_ocr_recognize_config_t *options,
    esp_vision_libs_ocr_text_t *out,
    esp_vision_libs_bytes_buffer_t *text);

/**
 * @brief Run OCR image preprocessing and return native tensors without a dictionary.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] outputs output_count caller-owned tensor buffers; native dtype and quantization
 *     are preserved.
 * @param[in] output_count Number of outputs, equal to model metadata output_count.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_ocr_recognizer_run_raw(
    esp_vision_libs_model_t model,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_ocr_recognizer_raw_config_t *config,
    esp_vision_libs_tensor_buffer_t *outputs,
    size_t output_count);

#endif
#ifdef __cplusplus
}
#endif
#endif /* ESP_VISION_LIBS_TASK_OCR_H */
