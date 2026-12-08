/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/image/draw.h
 * @brief Drawing and canvas masking.
 * @details Functions require ESP_VISION_LIBS_HAS_IMAGE. Images are modified in place. Primitive
 *     geometry uses destination coordinates; drawing clips to the canvas. Ordinary primitives
 *     support GRAY1, GRAY8 and RGB565_LE. Transform, palette and raw-format restrictions for
 *     draw_image are described in the component C API guide. Failed operations must not be consumed as completed
 *     images.
 */
#ifndef ESP_VISION_LIBS_IMAGE_DRAW_H
#define ESP_VISION_LIBS_IMAGE_DRAW_H

#include "esp_vision_libs/image/types.h"

#ifdef __cplusplus
extern "C" {
#endif
#if ESP_VISION_LIBS_HAS_IMAGE
/**
 * @brief Draw an arrow using the configured marker size and stroke.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] line Segment endpoints in destination pixel coordinates.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_draw_arrow(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_segment_t *line,
    const esp_vision_libs_marker_config_t *config);

/**
 * @brief Draw or fill a circle.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] circle Circle center and radius in destination pixels.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_draw_circle(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_circle_geometry_t *circle,
    const esp_vision_libs_draw_config_t *config);

/**
 * @brief Fill the image with a color, optionally through a mask.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] color RGB8 color; channels range from 0 to 255.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_draw_clear(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    esp_vision_libs_color_t color,
    const esp_vision_libs_mask_config_t *config);

/**
 * @brief Draw a cross centered at a point.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] center Marker center in destination pixel coordinates.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_draw_cross(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    esp_vision_libs_point_t center,
    const esp_vision_libs_marker_config_t *config);

/**
 * @brief Draw or fill a rotated ellipse.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] ellipse Ellipse center, radii in pixels and rotation in degrees.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_draw_ellipse(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_ellipse_geometry_t *ellipse,
    const esp_vision_libs_draw_config_t *config);

/**
 * @brief Composite a transformed source image or constant color onto a canvas.
 * @param[in] context Live context; serialize destruction with every user and child object.
 *     NULL requests direct, scratch-free compositing and returns ESP_VISION_LIBS_UNSUPPORTED
 *     for configurations requiring a context. A retry with a live context is safe.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] position Destination pixel position; clipping is applied at the canvas boundary.
 * @param[in] source_roi Optional rectangle in the source image; NULL selects the full source.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_draw_image(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_operand_t *source,
    esp_vision_libs_point_t position,
    const esp_vision_libs_rect_t *source_roi,
    const esp_vision_libs_transform_config_t *config);

/**
 * @brief Query sufficient workspace for supported clipped draw_image configurations.
 * @param[in] image Borrowed writable image descriptor; no pixels are written.
 * @param[in] source Borrowed image operand; no pixels are read.
 * @param[in] position Upper-left destination origin.
 * @param[in] source_roi Borrowed source rectangle; NULL selects the full source.
 * @param[in] config The same transform and palettes to pass to draw_image.
 * @param[out] workspace_bytes Sufficient bytes in either workspace pool. Includes alignment
 *     and source staging fallback. An empty or fully transparent draw may require zero bytes.
 * @return ESP_VISION_LIBS_OK for the supported row-band backend, ESP_VISION_LIBS_UNSUPPORTED
 *     when the configuration needs a different backend, or ESP_VISION_LIBS_INVALID_ARGUMENT
 *     for invalid input or arithmetic overflow. Failure leaves workspace_bytes unchanged.
 *     This query supports explicit nearest or bilinear GRAY8 palette draws to RGB565 and RGB565
 *     draws to GRAY8 without palettes. Support depends on the configured backend.
 */
esp_vision_libs_status_t esp_vision_libs_draw_image_workspace(
    const esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_operand_t *source,
    esp_vision_libs_point_t position,
    const esp_vision_libs_rect_t *source_roi,
    const esp_vision_libs_transform_config_t *config,
    size_t *workspace_bytes);

/**
 * @brief Draw oriented keypoint markers.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] points Borrowed array of count points; typed storage must be naturally aligned.
 * @param[in] count Number of elements in points.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_draw_keypoints(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_draw_keypoint_t *points,
    size_t count,
    const esp_vision_libs_marker_config_t *config);

/**
 * @brief Draw a line segment.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] line Segment endpoints in destination pixel coordinates.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_draw_line(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_segment_t *line,
    const esp_vision_libs_draw_config_t *config);

/**
 * @brief Draw connected point segments.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] points Borrowed array of count points; typed storage must be naturally aligned.
 * @param[in] count Number of elements in points.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_draw_polyline(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_point_t *points,
    size_t count,
    const esp_vision_libs_marker_config_t *config);

/**
 * @brief Query a sufficient workspace reservation for drawing a rectangle outline.
 * @param[in] image Caller-owned writable canvas with its actual capacity and layout.
 * @param[out] workspace_bytes Workspace in bytes. Keep this output outside the canvas descriptor and storage.
 * @return ESP_VISION_LIBS_OK on success. Failure leaves workspace_bytes unchanged.
 *
 * Use the result in either workspace pool of a context with an empty workspace for the call.
 * Canvas storage must be external to the context and its layout must match the query at draw time.
 * Filled rectangles use zero workspace on supported external canvases.
 * This query does not allocate, touch pixels, or include the context object's own allocation.
 */
esp_vision_libs_status_t esp_vision_libs_draw_rectangle_workspace(
    const esp_vision_libs_image_buffer_t *image,
    size_t *workspace_bytes);

/**
 * @brief Draw or fill a rectangle.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] rect Rectangle in destination pixel coordinates.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_draw_rectangle(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_rect_t *rect,
    const esp_vision_libs_draw_config_t *config);

/**
 * @brief Draw the supplied byte sequence using the built-in bitmap font.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] position Destination pixel position; clipping is applied at the canvas boundary.
 * @param[in] text Length-delimited text bytes; no implicit terminator.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_draw_text(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    esp_vision_libs_point_t position,
    esp_vision_libs_bytes_view_t text,
    const esp_vision_libs_text_config_t *config);

/**
 * @brief Query the workspace required for rectangle, circle and ellipse image masks.
 * @param[in] image Caller-owned writable image descriptor; its pixels are not modified.
 * @param[out] workspace_bytes Alignment-safe reservation for an empty context workspace.
 * @return ESP_VISION_LIBS_OK on success, otherwise an error leaving the output unchanged.
 * @details The bound includes the packed shape mask and any layout staging. It assumes the
 *     image storage is independent of the context and supports GRAY1, GRAY8 and RGB565_LE.
 */
esp_vision_libs_status_t esp_vision_libs_image_mask_workspace(
    const esp_vision_libs_image_buffer_t *image,
    size_t *workspace_bytes);

/**
 * @brief Clear pixels outside the specified circle.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] circle Circle center and radius in destination pixels.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_mask_circle(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_circle_geometry_t *circle);

/**
 * @brief Clear pixels outside the specified ellipse.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] ellipse Ellipse center, radii in pixels and rotation in degrees.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_mask_ellipse(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_ellipse_geometry_t *ellipse);

/**
 * @brief Clear pixels outside the specified rectangle.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in,out] image Caller-owned writable image descriptor and pixels, modified in place.
 * @param[in] rect Rectangle in destination pixel coordinates.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_mask_rectangle(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_rect_t *rect);

#endif /* ESP_VISION_LIBS_HAS_IMAGE */
#ifdef __cplusplus
}
#endif
#endif /* ESP_VISION_LIBS_IMAGE_DRAW_H */
