/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "boardconfig.h"

// Python exposure policies. Algorithm availability comes from Libs.
#ifndef ESP_VISION_PY_IMAGEIO
#define ESP_VISION_PY_IMAGEIO 1
#endif

// Gates image file loading, saving and ImageIO file streams.
#ifndef ESP_VISION_PY_IMAGE_FILE_IO
#define ESP_VISION_PY_IMAGE_FILE_IO 1
#endif

#ifndef ESP_VISION_PY_LINE_SEGMENTS
#define ESP_VISION_PY_LINE_SEGMENTS 1
#endif
