/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/image/filter.h
 * @brief Neighborhood and threshold filters.
 * @details Functions require ESP_VISION_LIBS_HAS_IMAGE. Source and destination must have matching
 *     dimensions and usually the same format. An exact supported in-place layout is permitted. Basic filters operate
 *     on GRAY1/GRAY8/RGB565_LE subject to operation-specific limits. Mask dimensions match the
 *     destination. Radius describes a square neighborhood of side 2*radius+1. Explicit
 *     configurations are required.
 */
#ifndef ESP_VISION_LIBS_IMAGE_FILTER_H
#define ESP_VISION_LIBS_IMAGE_FILTER_H

#include "esp_vision_libs/image/types.h"

#ifdef __cplusplus
extern "C" {
#endif
#if ESP_VISION_LIBS_HAS_IMAGE
/**
 * @brief Apply bilateral filtering with explicit spatial and color sigmas.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_bilateral(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_bilateral_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply an ordered list of inclusive threshold predicates.
 * @details Full-image GRAY8 or RGB565_LE to GRAY1 packing supports allocation-free
 *     exact-base compaction when the destination stride is at most the source stride.
 *     With a shared base, the destination must be writable and the source view must
 *     not be read again as the original image after success.
 * @param[in] context Live context, or NULL for matching GRAY1, GRAY8 or RGB565_LE
 *     source and destination formats, and for full-image GRAY8/RGB565_LE-to-GRAY1
 *     packing with NULL ROI and mask and zero disabled.
 * @param[in] source Borrowed source descriptor and pixels.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_binary(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_binary_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Subtract the source from its morphological closing.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_black_hat(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_morphology_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply morphological dilation followed by erosion.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_close(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_morphology_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply a caller-owned square integer convolution kernel.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_convolve(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_convolve_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply morphological dilation.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_dilate(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_morphology_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Compute a sufficient single-pool workspace for GRAY8 Canny edge detection.
 * @param[in] source Borrowed source view whose shape and format determine the workspace.
 * @param[in] roi Source-image rectangle; NULL selects the full image.
 * @param[out] workspace_bytes Required output for the workspace size, including alignment.
 * @return ESP_VISION_LIBS_OK, ESP_VISION_LIBS_INVALID_ARGUMENT, or ESP_VISION_LIBS_UNSUPPORTED
 *     for a format other than GRAY8.
 */
esp_vision_libs_status_t esp_vision_libs_image_canny_workspace(
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    size_t *workspace_bytes);

/**
 * @brief Detect edges using the selected simple or Canny method.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_edges(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_edges_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply morphological erosion.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_erode(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_morphology_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply Gaussian smoothing or unsharp filtering.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_gaussian(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_gaussian_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Query the workspace reservation for the direct Gaussian path.
 * @param[in] source Borrowed source image descriptor.
 * @param[in] config Gaussian configuration for the operation.
 * @param[out] workspace_bytes Sufficient bytes in either workspace pool of an idle context.
 * @return ESP_VISION_LIBS_OK for unmasked radius-one or any radius-two GRAY8 operation
 *     with safe Q16 coefficients. For radius two the reservation covers an in-place
 *     destination. A separate destination needs no row workspace. Configurations
 *     outside the direct path return ESP_VISION_LIBS_UNSUPPORTED. Failure leaves
 *     workspace_bytes unchanged.
 */
esp_vision_libs_status_t esp_vision_libs_image_gaussian_workspace(
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_gaussian_config_t *config,
    size_t *workspace_bytes);

/** @brief Operation families supported by the in-place workspace query. */
typedef enum {
    ESP_VISION_LIBS_FILTER_HISTEQ,
    ESP_VISION_LIBS_FILTER_MEAN,
    ESP_VISION_LIBS_FILTER_MEDIAN,
    ESP_VISION_LIBS_FILTER_MODE,
    ESP_VISION_LIBS_FILTER_MIDPOINT,
    ESP_VISION_LIBS_FILTER_CONVOLVE,
    ESP_VISION_LIBS_FILTER_GAUSSIAN,
    ESP_VISION_LIBS_FILTER_LAPLACIAN,
    ESP_VISION_LIBS_FILTER_BILATERAL,
    ESP_VISION_LIBS_FILTER_ERODE_DILATE,
    ESP_VISION_LIBS_FILTER_OPEN_CLOSE,
    ESP_VISION_LIBS_FILTER_HAT,
} esp_vision_libs_filter_workspace_kind_t;

/**
 * @brief Bound a full-frame in-place filter's scratch in an empty context workspace.
 * @param[in] kind Filter family. Histogram equalization must be nonadaptive.
 * @param[in] source Layout of the caller-owned image, independent of the context.
 * @param[in] radius Neighborhood radius, or zero for histogram equalization.
 * @param[in] mask Optional caller-owned mask with the same dimensions as the image.
 * @param[out] workspace_bytes Alignment-safe upper bound, unchanged on error.
 * @return ESP_VISION_LIBS_OK if sized, otherwise an error from esp_vision_libs_status_t.
 * @details The bound includes scratch for supported CPU fallbacks. A successful
 *     query does not validate parameters that do not affect storage, such as kernel values.
 */
esp_vision_libs_status_t esp_vision_libs_image_filter_workspace(
    esp_vision_libs_filter_workspace_kind_t kind,
    const esp_vision_libs_image_view_t *source,
    uint32_t radius,
    const esp_vision_libs_image_view_t *mask,
    size_t *workspace_bytes);

/**
 * @brief Query sufficient workspace for an unmasked 3×3 mean, median, mode, midpoint, erode or dilate.
 * @param[in] source Borrowed GRAY8 source descriptor.
 * @param[out] workspace_bytes Sufficient bytes in either workspace pool for in-place
 *     operation. A separate destination requires no row workspace.
 * @return ESP_VISION_LIBS_OK, ESP_VISION_LIBS_UNSUPPORTED for a different format, or
 *     ESP_VISION_LIBS_INVALID_ARGUMENT. Failure leaves workspace_bytes unchanged.
 */
esp_vision_libs_status_t esp_vision_libs_image_gray3_workspace(
    const esp_vision_libs_image_view_t *source, size_t *workspace_bytes);

/**
 * @brief Query row workspace for an in-place, radius-one RGB565 mean filter.
 * @param[in] source Borrowed RGB565_LE source descriptor. Uses the full image width, including
 *     for an ROI, and does not read pixel values. Stride padding does not count towards the size.
 * @param[out] workspace_bytes Sufficient bytes in either workspace pool for the in-place
 *     operation, with or without a mask. Disjoint output requires no row workspace.
 * @return ESP_VISION_LIBS_OK, ESP_VISION_LIBS_UNSUPPORTED for other formats, or
 *     ESP_VISION_LIBS_INVALID_ARGUMENT for an invalid descriptor, output or size overflow.
 *     Failure leaves workspace_bytes unchanged.
 */
esp_vision_libs_status_t esp_vision_libs_image_rgb565_mean3_workspace(
    const esp_vision_libs_image_view_t *source, size_t *workspace_bytes);

/**
 * @brief Apply global or adaptive histogram equalization.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_histeq(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_histeq_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Invert pixel channel values.
 * @param[in] context Live context, or NULL for unmasked full-image inversion
 *     with identical source and destination pixel layouts.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_invert(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_mask_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply a Laplacian filter with optional sharpening.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_laplacian(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_laplacian_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply a square mean filter.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_mean(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_filter_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply a neighborhood percentile filter.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_median(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_median_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Blend the neighborhood minimum and maximum.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_midpoint(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_midpoint_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Replace pixels with the neighborhood mode.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_mode(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_filter_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply morphological erosion followed by dilation.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_open(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_morphology_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Subtract morphological opening from the source.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_top_hat(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_morphology_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

#endif /* ESP_VISION_LIBS_HAS_IMAGE */
#ifdef __cplusplus
}
#endif
#endif /* ESP_VISION_LIBS_IMAGE_FILTER_H */
