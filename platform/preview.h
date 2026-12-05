/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdint.h>

#include "esp_err.h"
#include "image_source.h"

#ifdef __cplusplus
extern "C" {
#endif

void esp_vision_preview_init0(void);
void esp_vision_preview_deinit(void);

esp_err_t esp_vision_preview_flush(const esp_vision_image_source_t *source);

#ifdef __cplusplus
}
#endif
