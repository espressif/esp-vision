/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef ESP_VISION_LIBS_UTF8_H
#define ESP_VISION_LIBS_UTF8_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Input is borrowed for this call; a nonzero length requires a valid pointer. */
bool evl_utf8_valid(const uint8_t *data, size_t bytes);
#ifdef __cplusplus
}
#endif
#endif
