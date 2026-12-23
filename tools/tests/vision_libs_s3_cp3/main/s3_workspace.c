/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vision_libs.h"
#include "evl_resource.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

void evtest_reset(int enable);
unsigned evtest_hits(void);
unsigned evtest_mask(void);

static unsigned mod16, pool_id;

#define WORKSPACE_ARGS esp_vision_libs_context_t ctx, evl_pool_t pool, size_t n, size_t align, void **result
esp_vision_libs_status_t __real_evl_workspace_alloc(WORKSPACE_ARGS);
esp_vision_libs_status_t __wrap_evl_workspace_alloc(WORKSPACE_ARGS)
{
    esp_vision_libs_status_t status = __real_evl_workspace_alloc(ctx, pool, n, align, result);
    if (!status) {
        mod16 = (uintptr_t) * result & 15;
        pool_id = pool;
    }
    return status;
}

enum { W = 160, H = 48, AREA = W * H, GUARD = 32, N = 30, WARM = 3, VARIANTS = 16 };

static int compare(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static bool check(esp_vision_libs_context_t ctx, unsigned pool, unsigned shape, bool opening, uint8_t *data)
{
    uint8_t *pixels = data + GUARD;
    uint8_t *expected = data + AREA + 2 * GUARD;
    esp_vision_libs_image_view_t src = {pixels, AREA, W, H, W, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t dst = {pixels, AREA, W, H, W, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_median_config_t median = {.common.radius = 1, .percentile = 0.5f};
    const esp_vision_libs_morphology_config_t morph = {.radius = 1, .threshold = 4};
    int us[2][N];
    bool exact = true, guard = true, dispatch = true;
    unsigned offset = 16, count = 0;
    for (int i = -WARM; i < N; ++i) {
        for (int j = 0; j < 2; ++j) {
            int arm = (i + WARM + j) % 2;
            memset(data, 0xa7, AREA + 2 * GUARD);
            for (unsigned x = 0; x < AREA; ++x) {
                uint8_t v = (uint8_t)(37 * x + 53);
                pixels[x] = opening && v < 128 ? 0 : v;
            }
            evtest_reset(arm);
            mod16 = 16;
            int64_t start = esp_timer_get_time();
            int status = opening ? esp_vision_libs_image_open(ctx, &src, NULL, &morph, &dst) :
                         esp_vision_libs_image_median(ctx, &src, NULL, &median, &dst);
            int elapsed = (int)(esp_timer_get_time() - start);
            if (status || mod16 == 16 || pool != pool_id) {
                printf("S3_WORKSPACE_ERROR pool=%u shape=%u status=%d offset=%u pool_id=%u\n", pool, shape, status, mod16, pool_id);
                return false;
            }
            if (offset == 16) {
                offset = mod16;
                memcpy(expected, pixels, AREA);
            }
            const bool vector = arm && !mod16;
            unsigned calls = vector ? (opening ? 2 * H : H) : 0;
            unsigned mask = vector ? (opening ? 3U << 15 : 1U << 17) : 0;
            dispatch &= mod16 == offset && calls == evtest_hits() && mask == evtest_mask();
            exact &= !memcmp(pixels, expected, AREA);
            for (unsigned k = 0; k < GUARD; ++k) {
                guard &= data[k] == 0xa7 && pixels[AREA + k] == 0xa7;
            }
            if (i >= 0) {
                us[arm][i] = elapsed;
                count += evtest_hits();
            }
        }
        if (!(i % 8)) {
            vTaskDelay(1);
        }
    }
    for (int arm = 0; arm < 2; ++arm) {
        qsort(us[arm], N, sizeof(int), compare);
    }
    esp_vision_libs_memory_info_t memory;
    if (esp_vision_libs_context_get_memory_info(ctx, &memory)) {
        return false;
    }
    printf("S3_WORKSPACE pool=%u shape=%u op=%s mod16=%u n=%d hits=%u a50=%d a95=%d b50=%d b95=%d "
           "exact=%d guard=%d dispatch=%d wi=%zu wp=%zu\n", pool, shape, opening ? "open" : "median", offset,
           N, count, us[0][14], us[0][28], us[1][14], us[1][28], exact, guard, dispatch,
           memory.workspace_internal_high_water, memory.workspace_psram_high_water);
    return dispatch && exact && guard;
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(5000));
    printf("S3_AB_START mode=DX core=%d mhz=%u psram=%u elf=", xPortGetCoreID(),
           CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, CONFIG_SPIRAM_SPEED);
    const esp_app_desc_t *desc = esp_app_get_description();
    for (unsigned i = 0; i < sizeof(desc->app_elf_sha256); ++i) {
        printf("%02x", desc->app_elf_sha256[i]);
    }
    puts("");
    uint8_t *data = heap_caps_aligned_alloc(64, 2 * AREA + 2 * GUARD, MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM);
    unsigned failed = !data;
    for (unsigned pool = 0; data && pool < 2; ++pool) {
        const unsigned caps = MALLOC_CAP_8BIT | (pool ? MALLOC_CAP_SPIRAM : MALLOC_CAP_INTERNAL);
        const esp_vision_libs_context_config_t config = {
            .workspace_internal_bytes = pool ? 0 : 1024, .workspace_psram_bytes = pool ? 1024 : 0,
            .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
            .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
        };
        void *pads[VARIANTS] = {0};
        for (unsigned i = 0; i < VARIANTS; ++i) {
            pads[i] = heap_caps_malloc(64 + i * 4, caps);
            esp_vision_libs_context_t ctx = NULL;
            if (!pads[i] || esp_vision_libs_context_create(&config, &ctx)) {
                ++failed;
                break;
            }
            failed += !check(ctx, pool, i, false, data);
            failed += !check(ctx, pool, i, true, data);
            failed += esp_vision_libs_context_destroy(&ctx) != ESP_VISION_LIBS_OK;
            // Recreate the same allocation pattern using a lazy reservation
            // and exactly the three rows needed for opening. Shape 16..31.
            esp_vision_libs_context_config_t lazy = config;
            lazy.workspace_internal_bytes = lazy.workspace_psram_bytes = 0;
            if (esp_vision_libs_context_create(&lazy, &ctx) || evl_context_enter(ctx)) {
                ++failed;
                break;
            }
            esp_vision_libs_status_t status = evl_workspace_reserve_empty(ctx, (evl_pool_t)pool, 3 * W);
            evl_context_leave(ctx);
            failed += status != ESP_VISION_LIBS_OK || !check(ctx, pool, i + VARIANTS, true, data);
            failed += esp_vision_libs_context_destroy(&ctx) != ESP_VISION_LIBS_OK;
        }
        for (unsigned i = 0; i < VARIANTS; ++i) {
            free(pads[i]);
        }
    }
    free(data);
    failed += !heap_caps_check_integrity_all(true);
    puts(failed ? "S3_AB_FAIL" : "S3_AB_PASS");
    fflush(stdout);
}
