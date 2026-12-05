/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include "esp_app_desc.h"

static inline void native_elf_sha256(char output[65])
{
    static const char hex[] = "0123456789abcdef";
    // IDF's panic-safe string cache may contain only a short prefix. At
    // application start the full embedded ELF hash is readable from flash.
    const volatile uint8_t *hash = esp_app_get_description()->app_elf_sha256;
    for (size_t i = 0; i < 32; ++i) {
        const uint8_t byte = hash[i];
        output[2 * i] = hex[byte >> 4];
        output[2 * i + 1] = hex[byte & 15];
    }
    output[64] = '\0';
}
