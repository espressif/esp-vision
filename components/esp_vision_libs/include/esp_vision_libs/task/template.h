/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/task/template.h
 * @brief Template matching and eye location.
 * @details Functions require ESP_VISION_LIBS_HAS_FEATURES and GRAY8 images. Template correlation
 *     threshold is -1..1 and step is positive. find_eye requires an explicit ROI. A successful
 *     search can return valid=false.
 */
#ifndef ESP_VISION_LIBS_TASK_TEMPLATE_H
#define ESP_VISION_LIBS_TASK_TEMPLATE_H

#include "esp_vision_libs_context.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ESP_VISION_LIBS_SEARCH_EX = 0,
    ESP_VISION_LIBS_SEARCH_DS = 1
} esp_vision_libs_template_method_t;

typedef struct {
    bool valid;
    esp_vision_libs_rect_t box;
    float correlation;
} esp_vision_libs_template_result_t;

typedef struct {
    bool valid;
    esp_vision_libs_point_t center;
} esp_vision_libs_eye_result_t;

typedef struct {
    esp_vision_libs_template_method_t method;
    float threshold;
    uint32_t step;
} esp_vision_libs_template_config_t;

#if ESP_VISION_LIBS_HAS_FEATURES
/**
 * @brief Locate an eye in an explicit GRAY8 ROI.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] roi Required explicit in-bounds eye-search rectangle; NULL is invalid.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_find_eye(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    esp_vision_libs_eye_result_t *out);

/**
 * @brief Search for a GRAY8 template using the selected search method.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] template_image Borrowed GRAY8 template fitting inside the search ROI.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_match_template(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_image_view_t *template_image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_template_config_t *config,
    esp_vision_libs_template_result_t *out);

/**
 * @brief Query the workspace reservation for direct GRAY8 template searches.
 * @details Eligible diamond searches return zero. A live context is still required by the search.
 * @param[in] image Borrowed image descriptor and pixels.
 * @param[in] template_image Borrowed template image fitting inside the search ROI.
 * @param[in] roi Search rectangle, or NULL for the full image.
 * @param[in] config Borrowed search configuration.
 * @param[out] workspace_bytes Sufficient bytes in either workspace pool of an idle context.
 * @return ESP_VISION_LIBS_OK on success or ESP_VISION_LIBS_UNSUPPORTED for searches outside
 *     the direct path. Failure leaves workspace_bytes unchanged.
 */
esp_vision_libs_status_t esp_vision_libs_match_template_workspace(
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_image_view_t *template_image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_template_config_t *config,
    size_t *workspace_bytes);

#endif

#ifdef __cplusplus
}
#endif
#endif
