/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_heap_caps.h"
#include "sdkconfig.h"

#ifndef CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL
#define CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL 0
#endif

/* Keep the Runtime's internal/PSRAM ordering for both ordinary and aligned
 * allocations. Caller-specific scratch preferences are passed explicitly. */
static inline void *runtime_heap_alloc(size_t size, size_t alignment, bool prefer_psram)
{
#if defined(CONFIG_SPIRAM) && CONFIG_SPIRAM
    const bool psram_first = prefer_psram || size > CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL;
    const uint32_t internal = MALLOC_CAP_INTERNAL;
    const uint32_t psram = MALLOC_CAP_SPIRAM;
    const uint32_t pools[] = {
        psram_first ? psram : internal,
        psram_first ? internal : psram,
    };
#else
    (void)prefer_psram;
    const uint32_t pools[] = {MALLOC_CAP_INTERNAL};
#endif
    for (size_t i = 0; i < sizeof(pools) / sizeof(pools[0]); ++i) {
        const uint32_t caps = MALLOC_CAP_8BIT | pools[i];
        void *memory = alignment ? heap_caps_aligned_alloc(alignment, size, caps) : heap_caps_malloc(size, caps);
        if (memory) {
            return memory;
        }
    }
    return NULL;
}
