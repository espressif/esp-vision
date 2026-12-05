/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once
#include "image_feature_result.h"

/* Caller holds the context guard; this adapter serializes ZXing access. */
esp_vision_libs_status_t evl_zxing_read_barcodes(
    esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *image,
    esp_vision_libs_rect_t roi, const esp_vision_libs_codes_config_t *config,
    esp_vision_libs_barcode_buffer_t *out, esp_vision_libs_bytes_buffer_t *payload,
    evl_feature_reservation_t *reservation);
