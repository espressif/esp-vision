/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Two pending rows for the radius-one, in-place RGB565 mean filter. */
static inline bool evl_rgb565_mean_workspace(size_t width, size_t *bytes)
{
    if (width > SIZE_MAX / (2 * sizeof(uint16_t))) {
        return false;
    }
    *bytes = width * (2 * sizeof(uint16_t));
    return true;
}
