/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/** @file esp_vision_libs.h
 * @brief Core headers and operation headers enabled by the Libs build configuration.
 */
#ifndef ESP_VISION_LIBS_UMBRELLA_H
#define ESP_VISION_LIBS_UMBRELLA_H

#include "esp_vision_libs_context.h"

#if ESP_VISION_LIBS_HAS_IMAGE
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/math.h"
#include "esp_vision_libs/image/statistics.h"
#include "esp_vision_libs/image/transform.h"
#endif

#if ESP_VISION_LIBS_HAS_CODEC
#include "esp_vision_libs/image/codec.h"
#endif

#if ESP_VISION_LIBS_HAS_FEATURES
#include "esp_vision_libs/task/blob.h"
#include "esp_vision_libs/task/geometry.h"
#include "esp_vision_libs/task/tag.h"
#include "esp_vision_libs/task/template.h"
#endif

#if ESP_VISION_LIBS_HAS_FEATURES || ESP_VISION_LIBS_HAS_BARCODE
#include "esp_vision_libs/task/barcode.h"
#endif

#if ESP_VISION_LIBS_HAS_INFERENCE
#include "esp_vision_libs/model/model.h"
#include "esp_vision_libs/task/classification.h"
#endif

#if ESP_VISION_LIBS_HAS_ESPDL
#include "esp_vision_libs/task/detection.h"
#include "esp_vision_libs/task/ocr.h"
#include "esp_vision_libs/task/pose.h"
#endif

#if ESP_VISION_LIBS_HAS_TRACKING && ESP_VISION_LIBS_HAS_ESPDL
#include "esp_vision_libs/task/tracking.h"
#endif

#endif /* ESP_VISION_LIBS_UMBRELLA_H */
