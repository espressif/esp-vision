/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef ESP_VISION_LIBS_AREA_VALIDATION_H
#define ESP_VISION_LIBS_AREA_VALIDATION_H
#include "esp_vision_libs/image/transform.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/math.h"
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/statistics.h"
#include <math.h>
#include <stdint.h>

/* Check only the first and last sampled coordinates. Q16 steps are
 * nonnegative, so these endpoints bound every coordinate in between. */
static inline bool evl_area_axis_safe(uint32_t length, float scale, uint64_t scaled,
                                      int64_t placement, uint32_t canvas, bool mirror, bool whole,
                                      uint64_t step, bool clamp)
{
    int64_t start = placement > 0 ? placement : 0;
    int64_t end = placement + (int64_t)scaled;
    if (end > (int64_t)canvas) {
        end = canvas;
    }
    if (end <= start) {
        return true;
    }
    uint64_t visible = (uint64_t)(end - start);
    uint64_t skip;
    if (whole) {
        skip = 0;
        visible = scaled;
    } else if (mirror) {
        uint64_t allowed = scaled - visible;
        skip = (uint64_t)start < allowed ? (uint64_t)start : allowed;
    } else {
        skip = placement < 0 ? (uint64_t)(-placement) : 0;
    }
    if (skip > UINT64_MAX / 65536U) {
        return false;
    }
    float initial = (float)(skip * 65536U) / scale;
    if (!isfinite(initial) || initial < 0 || initial >= 0x1p63f) {
        return false;
    }
    uint64_t q = (uint64_t)initial;
    const uint64_t reserve = UINT64_C(32767) * 65536U + step + 1024U;
    const uint64_t maximum = (uint64_t)INT64_MAX - reserve;
    if (q > maximum || (visible && step && visible - 1 > (maximum - q) / step)) {
        return false;
    }
    uint64_t last = q + (visible - 1) * step;
    return clamp || (last >> 16) < length;
}

/* Called after static format support has been checked, before taking locks.
 * Positive Q16 steps and in-range endpoints imply each axis has a nonzero
 * edge weight and both staged rounded area denominators remain nonzero. */
static inline bool evl_area_safe(const esp_vision_libs_transform_config_t *config,
                                 uint32_t width, uint32_t height, float sx, float sy,
                                 uint32_t dst_width, uint32_t dst_height, int32_t x, int32_t y,
                                 bool exact_resize)
{
    if (config->interpolation != ESP_VISION_LIBS_AREA || width <= 1 || height <= 1 ||
            (sx >= 1.0f && sy >= 1.0f)) {
        return true;
    }
    uint64_t sw = exact_resize ? dst_width : (uint64_t)((float)width * sx);
    uint64_t sh = exact_resize ? dst_height : (uint64_t)((float)height * sy);
    if (!sw || !sh || !config->alpha) {
        return true;
    }
    if (config->alpha_palette) {
        size_t i = 0;
        while (i < 256 && !config->alpha_palette[i]) {
            ++i;
        }
        if (i == 256) {
            return true;
        }
    }
    uint64_t out_w = config->transpose ? sh : sw;
    uint64_t out_h = config->transpose ? sw : sh;
    int64_t left = x, top = y;
    if (config->center) {
        left += (int64_t)floorf((float)((int64_t)dst_width - (int64_t)out_w) / 2.0f);
        top += (int64_t)floorf((float)((int64_t)dst_height - (int64_t)out_h) / 2.0f);
    }
    if (left >= dst_width || top >= dst_height || left + (int64_t)out_w <= 0 || top + (int64_t)out_h <= 0) {
        return true;
    }
    float xf = 65536.0f / sx, yf = 65536.0f / sy;
    if (!isfinite(xf) || !isfinite(yf) || xf >= 0x1p31f || yf >= 0x1p31f) {
        return false;
    }
    uint64_t dx = (uint64_t)xf, dy = (uint64_t)yf;
    if (dx == 65536 && dy == 65536) {
        return true;
    }
    if (!dx || !dy) {
        return false;
    }
    if (config->transpose) {
        /* The transpose path resamples the full local image first. */
        return evl_area_axis_safe(width, sx, sw, 0, (uint32_t)sw, false, true, dx, false) &&
               evl_area_axis_safe(height, sy, sh, 0, (uint32_t)sh, false, true, dy, false);
    }
    return evl_area_axis_safe(width, sx, sw, left, dst_width, config->mirror_x, false, dx, exact_resize) &&
           evl_area_axis_safe(height, sy, sh, top, dst_height, config->mirror_y, false, dy, exact_resize);
}
#endif
