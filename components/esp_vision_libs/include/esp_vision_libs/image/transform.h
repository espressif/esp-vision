/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/image/transform.h
 * @brief Pixel access and transforms.
 * @details Functions require ESP_VISION_LIBS_HAS_IMAGE. get/set_pixel and color_convert do not
 *     acquire a context. Coordinates use source-image pixels; a NULL ROI selects the full source.
 *     Copy supports exact in-place layout only. Crop, convert and colorize require destination
 *     dimensions matching the ROI. Bayer/YUV output phase follows crop/transform geometry;
 *     arbitrary RGB-to-raw conversion is unsupported.
 */
#ifndef ESP_VISION_LIBS_IMAGE_TRANSFORM_H
#define ESP_VISION_LIBS_IMAGE_TRANSFORM_H

#include "esp_vision_libs/image/types.h"

#ifdef __cplusplus
extern "C" {
#endif
#if ESP_VISION_LIBS_HAS_IMAGE
/**
 * @brief Convert one color between binary, gray, RGB, LAB and YUV domains.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] destination_space Destination color domain; unused source channels must be zero.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_color_convert(
    const esp_vision_libs_color_value_t *source,
    esp_vision_libs_color_space_t destination_space,
    esp_vision_libs_color_value_t *out);

/**
 * @brief Map GRAY1/GRAY8 through a caller-owned 256-entry RGB565 palette.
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
esp_vision_libs_status_t esp_vision_libs_image_colorize(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_colorize_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Convert an ROI to GRAY1, GRAY8, RGB565_LE or RGB888.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_convert(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Copy all pixels, allowing an exact same-layout in-place no-op.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_copy(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Copy an ROI with matching destination dimensions and raw-format phase.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_crop(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Read a native pixel and its RGB representation when available.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] x Zero-based horizontal coordinate within the image.
 * @param[in] y Zero-based vertical coordinate within the image.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_get_pixel(
    const esp_vision_libs_image_view_t *image,
    int32_t x,
    int32_t y,
    esp_vision_libs_pixel_t *out);

/**
 * @brief Resize an ROI to the explicit destination width and height.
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
esp_vision_libs_status_t esp_vision_libs_image_resize(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_resize_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Write a native-format pixel at an in-bounds coordinate.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] x Zero-based horizontal coordinate within the image.
 * @param[in] y Zero-based vertical coordinate within the image.
 * @param[in] native_pixel Pixel value in the destination native format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_set_pixel(
    esp_vision_libs_image_buffer_t *image,
    int32_t x,
    int32_t y,
    uint32_t native_pixel);

/**
 * @brief Scale, mirror, transpose and color-map an ROI into a separate image.
 * @param[in] context NULL selects Libs-managed workspace and allows source and destination to share the same base address. Partial overlap is invalid.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_transform(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_transform_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

#endif /* ESP_VISION_LIBS_HAS_IMAGE */
#ifdef __cplusplus
}
#endif
#endif /* ESP_VISION_LIBS_IMAGE_TRANSFORM_H */
