/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/** @file esp_vision_libs_types.h
 * @brief Shared value types and borrowed image views, independent of operation gates.
 */
#ifndef ESP_VISION_LIBS_CORE_TYPES_H
#define ESP_VISION_LIBS_CORE_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Borrowed immutable native tensor bytes for one synchronous call. */
typedef struct {
    const void *data;
    size_t size_bytes;
} esp_vision_libs_tensor_view_t;

/** @brief Caller-owned native tensor storage; sizes and requirements are bytes. */
typedef struct {
    void *data;
    size_t capacity_bytes, size_bytes, required_bytes;
} esp_vision_libs_tensor_buffer_t;

typedef enum {
    ESP_VISION_LIBS_NEAREST = 0,
    ESP_VISION_LIBS_AREA = 1,
    ESP_VISION_LIBS_BILINEAR = 2,
    ESP_VISION_LIBS_BICUBIC = 3
} esp_vision_libs_interpolation_t;

typedef enum {
    ESP_VISION_LIBS_OK = 0,
    ESP_VISION_LIBS_INVALID_ARGUMENT = 1,
    ESP_VISION_LIBS_UNSUPPORTED = 2,
    ESP_VISION_LIBS_NO_MEMORY = 3,
    ESP_VISION_LIBS_BUFFER_TOO_SMALL = 4,
    ESP_VISION_LIBS_BUSY = 5,
    ESP_VISION_LIBS_IO_ERROR = 6,
    ESP_VISION_LIBS_MODEL_ERROR = 7,
    ESP_VISION_LIBS_BACKEND_ERROR = 8,
    ESP_VISION_LIBS_NOT_INITIALIZED = 9,
    ESP_VISION_LIBS_CALLBACK_ERROR = 10
} esp_vision_libs_status_t;

typedef enum {
    ESP_VISION_LIBS_GRAY1 = 0,
    ESP_VISION_LIBS_GRAY8 = 1,
    ESP_VISION_LIBS_RGB565_LE = 2,
    ESP_VISION_LIBS_RGB888 = 3,
    ESP_VISION_LIBS_BAYER_BGGR8 = 4,
    ESP_VISION_LIBS_BAYER_GBRG8 = 5,
    ESP_VISION_LIBS_BAYER_GRBG8 = 6,
    ESP_VISION_LIBS_BAYER_RGGB8 = 7,
    ESP_VISION_LIBS_YUYV422 = 8,
    ESP_VISION_LIBS_YVYU422 = 9
} esp_vision_libs_pixel_format_t;

typedef struct {
    uint32_t major, minor, patch;
} esp_vision_libs_version_t;

typedef struct {
    int32_t x, y;
} esp_vision_libs_point_t;

typedef struct {
    float x, y;
} esp_vision_libs_pointf_t;

typedef struct {
    int32_t x, y, width, height;
} esp_vision_libs_rect_t;

typedef struct {
    esp_vision_libs_point_t p1, p2;
} esp_vision_libs_segment_t;

typedef struct {
    esp_vision_libs_segment_t segment;
    uint32_t magnitude;
    int32_t theta_degrees, rho;
} esp_vision_libs_line_t;

typedef struct {
    int32_t x, y, radius;
} esp_vision_libs_circle_geometry_t;

typedef struct {
    int32_t x, y, radius_x, radius_y;
    float rotation_degrees;
} esp_vision_libs_ellipse_geometry_t;

typedef struct {
    uint8_t r, g, b;
} esp_vision_libs_color_t;

typedef struct {
    size_t offset, count;
} esp_vision_libs_range_t;

typedef struct {
    size_t offset, length;
} esp_vision_libs_bytes_ref_t;

typedef struct {
    const uint8_t *data;
    size_t size_bytes;
} esp_vision_libs_bytes_view_t;

typedef struct {
    uint8_t *data;
    size_t capacity_bytes, size_bytes, required_bytes;
} esp_vision_libs_bytes_buffer_t;

typedef struct {
    uint32_t *items;
    size_t capacity, count, required_count;
} esp_vision_libs_u32_buffer_t;

typedef struct {
    float *items;
    size_t capacity, count, required_count;
} esp_vision_libs_float_buffer_t;

/** @brief Borrowed pixels. Dimensions are pixels, stride and accessible span are bytes. */
typedef struct {
    const void *data;
    size_t size_bytes;
    uint32_t width, height;
    size_t stride_bytes;
    esp_vision_libs_pixel_format_t format;
} esp_vision_libs_image_view_t;

/** @brief Caller-owned writable image; layout remains required even at zero capacity. */
typedef struct {
    void *data;
    size_t capacity_bytes;
    uint32_t width, height;
    size_t stride_bytes;
    esp_vision_libs_pixel_format_t format;
} esp_vision_libs_image_buffer_t;

/**
 * @brief Borrow an initialized span of a writable image as a read-only view.
 * @param[in] buffer Image descriptor and storage owned by the caller.
 * @param[in] valid_bytes Initialized, accessible bytes starting at buffer->data, including any
 *     inter-row padding; at most capacity_bytes and at least the image's addressed span.
 * @param[out] out Descriptor outside the buffer descriptor and pixel storage. Failure preserves it.
 * @return OK on success, INVALID_ARGUMENT for invalid descriptors, layout, span or overlap.
 *
 * No pixels are copied and no allocation is performed. The view borrows the same pointer,
 * dimensions, stride and format, with size_bytes set to valid_bytes. The caller must keep the
 * storage alive and unchanged until every reader has finished, and must own write permission
 * before writing to it again. This conversion does not initialize bytes or extend their validity.
 */
esp_vision_libs_status_t esp_vision_libs_image_buffer_as_view(
    const esp_vision_libs_image_buffer_t *buffer,
    size_t valid_bytes,
    esp_vision_libs_image_view_t *out);

#ifdef __cplusplus
}
#endif
#endif /* ESP_VISION_LIBS_CORE_TYPES_H */
