/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef VISION_LIBS_S2_IMAGE_FIXTURE_MEMORY_H
#define VISION_LIBS_S2_IMAGE_FIXTURE_MEMORY_H
#include "esp_vision_libs_context.h"
/* Positive image fixtures share the host's public-ABI assertions on device,
 * but their scratch buffers belong in PSRAM on memory-constrained boards.
 * Explicit exhaustion/fallback policy fixtures do not use this adjustment. */
static inline void s2_image_fixture_memory(esp_vision_libs_context_config_t *configuration)
{
#ifdef ESP_PLATFORM
    configuration->workspace_internal_bytes = 4096;
    if (configuration->workspace_psram_bytes < 1024 * 1024) {
        configuration->workspace_psram_bytes = 1024 * 1024;
    }
    if (configuration->persistent_psram_limit < 4 * 1024 * 1024) {
        configuration->persistent_psram_limit = 4 * 1024 * 1024;
    }
    if (configuration->total_peak_psram_limit < 8 * 1024 * 1024) {
        configuration->total_peak_psram_limit = 8 * 1024 * 1024;
    }
#else
    (void)configuration;
#endif
}
#endif
