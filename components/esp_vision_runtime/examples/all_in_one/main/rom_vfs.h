/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stddef.h>
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const char *name;
    const unsigned char *begin, *end;
} native_rom_asset_t;
extern const native_rom_asset_t native_rom_assets[];
extern const size_t native_rom_asset_count;
esp_err_t native_rom_vfs_register(void);
esp_err_t native_rom_vfs_unregister(void);
#ifdef __cplusplus
}
#endif
