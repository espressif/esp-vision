/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef VISION_LIBS_S2_SYSTEM_HEAP_CONTRACT_H
#define VISION_LIBS_S2_SYSTEM_HEAP_CONTRACT_H
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
typedef struct {
    size_t internal_free, internal_largest, psram_free, psram_largest;
} s2_system_heap;
static inline void s2_test_after_call(const char *operation, int64_t started)
{
    const int64_t elapsed = esp_timer_get_time() - started;
    if (elapsed > 5000000) {
        printf("S2_SLOW_CALL %s elapsed_us=%lld\n", operation, (long long)elapsed);
    }
    /* Let IDLE run between independent test calls, never inside a measured
     * operation and never by changing the watchdog configuration. */
    vTaskDelay(1);
}
static inline s2_system_heap s2_read_system_heap(void)
{
    const s2_system_heap value = {
        heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
        heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
    };
    return value;
}
static inline bool s2_same_system_heap(s2_system_heap a, s2_system_heap b)
{
    return a.internal_free == b.internal_free && a.internal_largest == b.internal_largest &&
           a.psram_free == b.psram_free && a.psram_largest == b.psram_largest;
}
static inline bool s2_stable_system_heap(s2_system_heap *out)
{
    s2_system_heap previous = s2_read_system_heap();
    unsigned equal = 0;
    for (unsigned attempt = 0; attempt < 30; ++attempt) {
        vTaskDelay(1);
        const s2_system_heap current = s2_read_system_heap();
        equal = s2_same_system_heap(previous, current) ? equal + 1 : 0;
        if (equal == 3) {
            *out = current;
            return true;
        }
        previous = current;
    }
    puts("S2_SYSTEM_HEAP_UNSTABLE");
    return false;
}
static inline bool s2_check_system_heap(s2_system_heap expected)
{
    s2_system_heap actual;
    if (!s2_stable_system_heap(&actual)) {
        return false;
    }
    if (!s2_same_system_heap(expected, actual)) {
        printf("S2_SYSTEM_HEAP_DRIFT internal_free=%zu/%zu internal_largest=%zu/%zu psram_free=%zu/%zu psram_largest=%zu/%zu\n",
               expected.internal_free, actual.internal_free, expected.internal_largest, actual.internal_largest,
               expected.psram_free, actual.psram_free, expected.psram_largest, actual.psram_largest);
        return false;
    }
    return true;
}
#endif
