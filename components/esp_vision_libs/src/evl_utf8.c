/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_utf8.h"

bool evl_utf8_valid(const uint8_t *data, size_t bytes)
{
    size_t i = 0;
    while (i < bytes) {
        uint32_t value = data[i++];
        size_t tails = 0;
        uint32_t minimum = 0;
        if (value < 0x80) {
            continue;
        }
        if (value >= 0xc2 && value <= 0xdf) {
            value &= 0x1f;
            tails = 1;
            minimum = 0x80;
        } else if (value >= 0xe0 && value <= 0xef) {
            value &= 0x0f;
            tails = 2;
            minimum = 0x800;
        } else if (value >= 0xf0 && value <= 0xf4) {
            value &= 7;
            tails = 3;
            minimum = 0x10000;
        } else {
            return false;
        }
        if (tails > bytes - i) {
            return false;
        }
        while (tails--) {
            const uint8_t b = data[i++];
            if ((b & 0xc0) != 0x80) {
                return false;
            }
            value = value * 64 + (b & 63);
        }
        if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) {
            return false;
        }
    }
    return true;
}
