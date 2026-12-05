/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "jpeg_validate.h"
#include "esp_vision_libs/image/codec.h"

bool esp_vision_jpeg_validate(const uint8_t *data, size_t size, uint32_t width, uint32_t height)
{
    return esp_vision_libs_jpeg_validate(data, size, width, height);
}
