/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/image/statistics.h
 * @brief Histograms, statistics and regression.
 * @details Functions require ESP_VISION_LIBS_HAS_IMAGE. Image statistics use binary, gray or LAB
 *     channels for GRAY1, GRAY8 or RGB565_LE. Standalone histogram helpers have no context. This
 *     limitation also applies to backend cleanup failures.
 */
#ifndef ESP_VISION_LIBS_IMAGE_STATISTICS_H
#define ESP_VISION_LIBS_IMAGE_STATISTICS_H

#include "esp_vision_libs/image/types.h"

#ifdef __cplusplus
extern "C" {
#endif
#if ESP_VISION_LIBS_HAS_IMAGE
/**
 * @brief Calculate channel values at a percentile of a supplied histogram.
 * @param[in] histogram Borrowed channel bins and their explicit lengths.
 * @param[in] percentile Finite fraction in the inclusive range 0..1.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_histogram_percentile(
    const esp_vision_libs_histogram_view_t *histogram,
    float percentile,
    esp_vision_libs_channel_values_t *out);

/**
 * @brief Calculate channel statistics from a supplied histogram.
 * @param[in] histogram Borrowed channel bins and their explicit lengths.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_histogram_statistics(
    const esp_vision_libs_histogram_view_t *histogram,
    esp_vision_libs_statistics_t *out);

/**
 * @brief Calculate automatic channel thresholds from a supplied histogram.
 * @param[in] histogram Borrowed channel bins and their explicit lengths.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_histogram_threshold(
    const esp_vision_libs_histogram_view_t *histogram,
    esp_vision_libs_channel_values_t *out);

/**
 * @brief Bound histogram scratch for an empty workspace.
 * @param[in] image Caller-owned image, independent of the context.
 * @param[in] config Histogram bin counts, thresholds and optional difference image.
 * @param[out] workspace_bytes Alignment-safe bound, unchanged on error.
 * @return ESP_VISION_LIBS_OK if sized, otherwise an error from esp_vision_libs_status_t.
 * @details The caller supplies the output bins separately. The bound applies to any valid ROI.
 */
esp_vision_libs_status_t esp_vision_libs_image_histogram_workspace(
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_histogram_config_t *config,
    size_t *workspace_bytes);

/**
 * @brief Calculate caller-buffered channel histograms over an ROI.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_histogram(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_histogram_config_t *config,
    esp_vision_libs_histogram_buffer_t *out);

/**
 * @brief Fit a line to threshold-matching pixels in an ROI.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_regression(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_regression_config_t *config,
    esp_vision_libs_regression_result_t *out);

/**
 * @brief Calculate channel statistics over an ROI.
 * @param[in] context NULL selects Libs-managed histogram workspace.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_statistics(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_histogram_config_t *config,
    esp_vision_libs_statistics_t *out);

#endif /* ESP_VISION_LIBS_HAS_IMAGE */
#ifdef __cplusplus
}
#endif
#endif /* ESP_VISION_LIBS_IMAGE_STATISTICS_H */
