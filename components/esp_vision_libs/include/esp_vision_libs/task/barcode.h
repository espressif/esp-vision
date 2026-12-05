/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/task/barcode.h
 * @brief QR and one-dimensional codes.
 * @details QR requires ESP_VISION_LIBS_HAS_FEATURES; one-dimensional codes require
 *     ESP_VISION_LIBS_HAS_BARCODE. GRAY8/RGB565_LE images are supported. QR payloads are binary;
 *     barcode HRI is UTF-8. Neither has an added NUL. Enum presence does not advertise support for
 *     every barcode type. Record and payload buffers must not overlap any input or each other.
 */
#ifndef ESP_VISION_LIBS_TASK_BARCODE_H
#define ESP_VISION_LIBS_TASK_BARCODE_H

#include "esp_vision_libs_context.h"
#include "esp_vision_libs/task/result_allocator.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ESP_VISION_LIBS_ECC_L = 0,
    ESP_VISION_LIBS_ECC_M = 1,
    ESP_VISION_LIBS_ECC_Q = 2,
    ESP_VISION_LIBS_ECC_H = 3
} esp_vision_libs_qr_ecc_t;

typedef enum {
    ESP_VISION_LIBS_QR_NUMERIC = 0,
    ESP_VISION_LIBS_QR_ALPHANUMERIC = 1,
    ESP_VISION_LIBS_QR_BINARY = 2,
    ESP_VISION_LIBS_QR_KANJI = 3,
    ESP_VISION_LIBS_QR_MIXED = 4
} esp_vision_libs_qr_data_t;

typedef struct {
    esp_vision_libs_rect_t box;
    esp_vision_libs_point_t corners[4];
    esp_vision_libs_bytes_ref_t payload;
    uint8_t version, mask;
    esp_vision_libs_qr_ecc_t ecc_level;
    esp_vision_libs_qr_data_t data_type;
    uint32_t eci;
} esp_vision_libs_qrcode_t;

typedef struct {
    esp_vision_libs_qrcode_t *items;
    size_t capacity, count, required_count;
} esp_vision_libs_qrcode_buffer_t;

typedef struct {
    size_t max_results, max_payload_bytes;
} esp_vision_libs_codes_config_t;

typedef enum {
    ESP_VISION_LIBS_BAR_EAN2 = 0,
    ESP_VISION_LIBS_BAR_EAN5 = 1,
    ESP_VISION_LIBS_BAR_EAN8 = 2,
    ESP_VISION_LIBS_BAR_UPCE = 3,
    ESP_VISION_LIBS_BAR_ISBN10 = 4,
    ESP_VISION_LIBS_BAR_UPCA = 5,
    ESP_VISION_LIBS_BAR_EAN13 = 6,
    ESP_VISION_LIBS_BAR_ISBN13 = 7,
    ESP_VISION_LIBS_BAR_I25 = 8,
    ESP_VISION_LIBS_BAR_DATABAR = 9,
    ESP_VISION_LIBS_BAR_DATABAR_EXP = 10,
    ESP_VISION_LIBS_BAR_CODABAR = 11,
    ESP_VISION_LIBS_BAR_CODE39 = 12,
    ESP_VISION_LIBS_BAR_PDF417 = 13,
    ESP_VISION_LIBS_BAR_CODE93 = 14,
    ESP_VISION_LIBS_BAR_CODE128 = 15,
    ESP_VISION_LIBS_BAR_UNKNOWN = 16
} esp_vision_libs_barcode_type_t;

typedef struct {
    esp_vision_libs_rect_t box;
    esp_vision_libs_point_t corners[4];
    esp_vision_libs_bytes_ref_t payload;
    esp_vision_libs_barcode_type_t type;
    float rotation_radians;
    int32_t quality;
} esp_vision_libs_barcode_t;

typedef struct {
    esp_vision_libs_barcode_t *items;
    size_t capacity, count, required_count;
} esp_vision_libs_barcode_buffer_t;

#if ESP_VISION_LIBS_HAS_BARCODE
/**
 * @brief Decode Code 128 and EAN/UPC into caller-owned records and UTF-8 bytes.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @param[in,out] payload Caller-owned payload byte buffer. Records reference offsets and lengths;
 *     bytes may contain NUL.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_find_barcodes(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_codes_config_t *config,
    esp_vision_libs_barcode_buffer_t *out,
    esp_vision_libs_bytes_buffer_t *payload);

/**
 * @brief Detect in one scan and allocate storage for the detected results.
 * @param[in] context Live context with workspace as required by the fixed-buffer variant.
 * @param[in] image Borrowed immutable image descriptor and pixels.
 * @param[in] roi Borrowed rectangle; NULL selects the full image.
 * @param[in] config Borrowed detector settings and output limits.
 * @param[in] allocator Borrowed synchronous allocator; see esp_vision_libs_allocate_results_fn.
 * @param[in,out] out Zero-initialized result descriptor. On success, holds caller-owned storage
 *     and actual counts.
 * @param[in,out] payload Zero-initialized descriptor for the caller-owned decoded bytes.
 * @return ESP_VISION_LIBS_OK on success, ESP_VISION_LIBS_BUFFER_TOO_SMALL if the output
 *     limits or the returned capacities are insufficient, or another Libs failure status.
 *     Failure publishes no storage or results. Only insufficient capacity reports requirements.
 */
esp_vision_libs_status_t esp_vision_libs_find_barcodes_with_allocator(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_codes_config_t *config,
    const esp_vision_libs_result_allocator_t *allocator,
    esp_vision_libs_barcode_buffer_t *out,
    esp_vision_libs_bytes_buffer_t *payload);

#endif

#if ESP_VISION_LIBS_HAS_FEATURES
/**
 * @brief Decode QR codes into caller-owned records and binary payload bytes.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @param[in,out] payload Caller-owned payload byte buffer. Records reference offsets and lengths;
 *     bytes may contain NUL.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_find_qrcodes(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_codes_config_t *config,
    esp_vision_libs_qrcode_buffer_t *out,
    esp_vision_libs_bytes_buffer_t *payload);

/**
 * @brief Detect in one scan and allocate storage for the detected results.
 * @param[in] context Live context with workspace as required by the fixed-buffer variant.
 * @param[in] image Borrowed immutable image descriptor and pixels.
 * @param[in] roi Borrowed rectangle; NULL selects the full image.
 * @param[in] config Borrowed detector settings and output limits.
 * @param[in] allocator Borrowed synchronous allocator; see esp_vision_libs_allocate_results_fn.
 * @param[in,out] out Zero-initialized result descriptor. On success, holds caller-owned storage
 *     and actual counts.
 * @param[in,out] payload Zero-initialized descriptor for the caller-owned decoded bytes.
 * @return ESP_VISION_LIBS_OK on success, ESP_VISION_LIBS_BUFFER_TOO_SMALL if the output
 *     limits or the returned capacities are insufficient, or another Libs failure status.
 *     Failure publishes no storage or results. Only insufficient capacity reports requirements.
 */
esp_vision_libs_status_t esp_vision_libs_find_qrcodes_with_allocator(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_codes_config_t *config,
    const esp_vision_libs_result_allocator_t *allocator,
    esp_vision_libs_qrcode_buffer_t *out,
    esp_vision_libs_bytes_buffer_t *payload);

#endif

#ifdef __cplusplus
}
#endif
#endif
