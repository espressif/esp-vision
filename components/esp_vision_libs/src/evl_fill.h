/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "esp_vision_libs/image/draw.h"
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

/* PSRAM traffic can evict the fill dispatch and the first stores from L2.
 * Keep the short path resident for P4 PIE and PPA fills. Calls still
 * require normal task context and enabled flash and data caches. */
#if defined(ESP_PLATFORM) && CONFIG_IDF_TARGET_ESP32P4 && \
        (CONFIG_ESP_VISION_LIBS_PPA_FILL || CONFIG_ESP_VISION_LIBS_DRAW_FILL_PIE)
#include "esp_attr.h"
#define EVL_FILL_HOT IRAM_ATTR
#else
#define EVL_FILL_HOT
#endif

/* Validated unmasked GRAY8 or RGB565 destination, context already held.
 * A null rectangle denotes the whole image. No scratch or failure after writes. */
esp_vision_libs_status_t evl_image_backend_fill_locked(esp_vision_libs_image_buffer_t *,
                                                       const esp_vision_libs_rect_t *, uint32_t);
