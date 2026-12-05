/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include "sdkconfig.h"

#if CONFIG_ESP_VISION_LIBS_PPA_FILL || CONFIG_ESP_VISION_LIBS_PPA_SRM || CONFIG_ESP_VISION_LIBS_PPA_BLEND
#include "evl_ppa.h"
#else
static inline void evl_ppa_camera_reserve(void)
{
}

static inline void evl_ppa_camera_release(bool stopped)
{
    (void)stopped;
}
#endif
