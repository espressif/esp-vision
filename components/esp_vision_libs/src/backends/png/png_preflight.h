/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_PNG_PREFLIGHT_H
#define EVL_PNG_PREFLIGHT_H
#include "esp_vision_libs_context.h"

/* Inspect only the signature and fixed IHDR, without allocation or output
 * mutation on failure. Later chunk errors are intentionally not inspected. */
esp_vision_libs_status_t evl_png_preflight(esp_vision_libs_bytes_view_t encoded, uint32_t *width, uint32_t *height);
#endif
