/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

// YUYV stores Cb at byte 1 and Cr at byte 3. Only change the interpretation
// at color conversion, never the format tags used for raw copies and crops.
#ifdef CONFIG_ESP_VISION_LIBS_LEGACY_YUV422_CHROMA
#define EVL_YUV422_CB_FIRST(is_yuyv) (!(is_yuyv))
#else
#define EVL_YUV422_CB_FIRST(is_yuyv) (is_yuyv)
#endif
