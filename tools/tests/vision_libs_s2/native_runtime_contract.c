/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_contract.h"
#include "evl_image.h"
#include "evl_imlib_platform.h"
#include "evl_imlib_symbols.h"
#include "fb_alloc.h"
#include "umm_malloc.h"
#include "host_port.h"
#include <assert.h>
#include <stdio.h>

static bool fake_clock;
static uint64_t now;
static unsigned yields;
uint64_t __real_evl_port_now_us(void);
void __real_evl_port_yield(void);
uint64_t __wrap_evl_port_now_us(void)
{
    return fake_clock ? now : __real_evl_port_now_us();
}
void __wrap_evl_port_yield(void)
{
    if (!fake_clock) {
        __real_evl_port_yield();
        return;
    }
    ++yields;
    now += 50000; /* Scheduler latency must not count as algorithm work. */
}
static esp_vision_libs_status_t poll_scope(evl_imlib_scope_t *scope, void *unused)
{
    (void)scope; (void)unused;
    const unsigned baseline = yields;
    for (unsigned i = 0; i < 1000; ++i) {
        evl_native_poll();
    }
    assert(yields == baseline);
    now += 9999; evl_native_poll(); assert(yields == baseline);
    ++now; evl_native_poll(); assert(yields == baseline + 1);
    for (unsigned i = 0; i < 1000; ++i) {
        evl_native_poll();
    }
    assert(yields == baseline + 1);
    now += 9999; evl_native_poll(); assert(yields == baseline + 1);
    ++now; evl_native_poll(); assert(yields == baseline + 2);
    return ESP_VISION_LIBS_OK;
}
static esp_vision_libs_status_t exhaust_scope(evl_imlib_scope_t *scope, void *unused)
{
    (void)unused;
    void *reserved = NULL;
    assert(evl_imlib_alloc(scope, EVL_POOL_PSRAM, 1024, 1, &reserved) == ESP_VISION_LIBS_OK && reserved);
    const evl_workspace_mark_t mark = evl_workspace_mark(evl_imlib_context(scope));
    assert(mark.psram_used == 1024 && mark.internal_used == 0);
    const size_t internal = test_port_live(EVL_POOL_INTERNAL), psram = test_port_live(EVL_POOL_PSRAM);
    void *heap = umm_malloc(32);
    assert(heap && test_port_live(EVL_POOL_INTERNAL) == internal && test_port_live(EVL_POOL_PSRAM) > psram);
    umm_free(heap);
    /* With PSRAM reserved but used up, a second allocation cannot silently
     * change pools unless the context explicitly allows that fallback. */
    assert(fb_alloc(1, FB_ALLOC_NO_HINT));
    return ESP_VISION_LIBS_OK;
}
int vision_libs_s2_native_runtime_contract(void)
{
    esp_vision_libs_context_config_t limits = {0};
    limits.workspace_internal_bytes = 4096;
    limits.workspace_psram_bytes = 1024;
    limits.persistent_internal_limit = limits.total_peak_internal_limit = 32768;
    limits.persistent_psram_limit = limits.total_peak_psram_limit = 8192;
    for (unsigned fallback = 0; fallback < 2; ++fallback) {
        limits.allow_psram_fallback_to_internal = fallback != 0;
        esp_vision_libs_context_t context = NULL;
        assert(esp_vision_libs_context_create(&limits, &context) == ESP_VISION_LIBS_OK);
        const size_t internal = test_port_live(EVL_POOL_INTERNAL), psram = test_port_live(EVL_POOL_PSRAM);
        for (unsigned retry = 0; retry < 3; ++retry) {
            const esp_vision_libs_status_t result = evl_native_execute(context, exhaust_scope, NULL);
            assert(result == (fallback ? ESP_VISION_LIBS_OK : ESP_VISION_LIBS_NO_MEMORY));
            assert(test_port_live(EVL_POOL_INTERNAL) == internal && test_port_live(EVL_POOL_PSRAM) == psram);
        }
        fake_clock = true; now = 100; yields = 0;
        assert(evl_native_execute(context, poll_scope, NULL) == ESP_VISION_LIBS_OK);
        now += 100000;
        evl_native_poll(); assert(yields == 2); /* No scope: no yield. */
        assert(evl_native_execute(context, poll_scope, NULL) == ESP_VISION_LIBS_OK);
        assert(yields == 4); /* New scope starts a fresh work interval. */
        fake_clock = false;
        assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK);
    }
    puts("VISION_LIBS_S2_NATIVE_RUNTIME_PASS");
    return 0;
}
