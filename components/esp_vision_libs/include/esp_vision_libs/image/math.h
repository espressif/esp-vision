/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/image/math.h
 * @brief Image arithmetic and logic.
 * @details Functions require ESP_VISION_LIBS_HAS_IMAGE. An operand is a borrowed image or constant
 *     RGB color. Configurations specify operand placement and transformation. Only exact supported
 *     source/destination in-place layout is accepted; partial overlap and overlap with a separate
 *     operand are rejected. NULL context selects the allocation-free pointwise path and returns
 *     ESP_VISION_LIBS_UNSUPPORTED if geometry, format or options require the generic path.
 */
#ifndef ESP_VISION_LIBS_IMAGE_MATH_H
#define ESP_VISION_LIBS_IMAGE_MATH_H

#include "esp_vision_libs/image/types.h"

#ifdef __cplusplus
extern "C" {
#endif
#if ESP_VISION_LIBS_HAS_IMAGE
/**
 * @brief Add a transformed image or constant color with channel saturation.
 * @param[in] context Live context, or NULL for an allocation-free pointwise operation.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] operand Borrowed image operand or constant RGB color selected by kind.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_add(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply bitwise AND with a transformed image or constant color.
 * @param[in] context Live context, or NULL for an allocation-free pointwise operation.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] operand Borrowed image operand or constant RGB color selected by kind.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_and(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Compute absolute channel differences.
 * @param[in] context Live context, or NULL for an allocation-free pointwise operation.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] operand Borrowed image operand or constant RGB color selected by kind.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_difference(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Select the larger value in each channel.
 * @param[in] context Live context, or NULL for an allocation-free pointwise operation.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] operand Borrowed image operand or constant RGB color selected by kind.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_max(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Select the smaller value in each channel.
 * @param[in] context Live context, or NULL for an allocation-free pointwise operation.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] operand Borrowed image operand or constant RGB color selected by kind.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_min(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply bitwise NAND with an image or constant color.
 * @param[in] context Live context, or NULL for an allocation-free pointwise operation.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] operand Borrowed image operand or constant RGB color selected by kind.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_nand(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply bitwise NOR with an image or constant color.
 * @param[in] context Live context, or NULL for an allocation-free pointwise operation.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] operand Borrowed image operand or constant RGB color selected by kind.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_nor(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply bitwise OR with an image or constant color.
 * @param[in] context Live context, or NULL for an allocation-free pointwise operation.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] operand Borrowed image operand or constant RGB color selected by kind.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_or(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Subtract source channels from operand channels with saturation.
 * @param[in] context Live context, or NULL for an allocation-free pointwise operation.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] operand Borrowed image operand or constant RGB color selected by kind.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_rsub(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Subtract operand channels from source channels with saturation.
 * @param[in] context Live context, or NULL for an allocation-free pointwise operation.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] operand Borrowed image operand or constant RGB color selected by kind.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_sub(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply bitwise XNOR with an image or constant color.
 * @param[in] context Live context, or NULL for an allocation-free pointwise operation.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] operand Borrowed image operand or constant RGB color selected by kind.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_xnor(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Apply bitwise XOR with an image or constant color.
 * @param[in] context Live context, or NULL for an allocation-free pointwise operation.
 * @param[in] source Borrowed source descriptor or value; keep nested storage immutable during the call.
 * @param[in] operand Borrowed image operand or constant RGB color selected by kind.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_xor(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

#endif /* ESP_VISION_LIBS_HAS_IMAGE */
#ifdef __cplusplus
}
#endif
#endif /* ESP_VISION_LIBS_IMAGE_MATH_H */
