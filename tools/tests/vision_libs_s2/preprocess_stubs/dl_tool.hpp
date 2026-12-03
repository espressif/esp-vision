/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <cmath>

namespace dl::tool {
/* ESP32-P4 uses the RNE conversion, and ESP32-S3 rounds the float
 * sum input + 0.5f down. Use host math under FE_TONEAREST to model both. */
inline int round(float input)
{
#ifdef TEST_ROUND_HALF_UP
    return static_cast<int>(std::floor(input + 0.5f));
#else
    return static_cast<int>(std::nearbyint(input));
#endif
}
}
