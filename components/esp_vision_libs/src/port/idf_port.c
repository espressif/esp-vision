/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_port.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdalign.h>

void *evl_port_alloc(size_t size, evl_pool_t pool)
{
    if (!size || (pool != EVL_POOL_INTERNAL && pool != EVL_POOL_PSRAM)) {
        return NULL;
    }
    const uint32_t capabilities = MALLOC_CAP_8BIT |
                                  (pool == EVL_POOL_INTERNAL ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
    return heap_caps_aligned_alloc(alignof(max_align_t), size, capabilities);
}

void evl_port_free(void *pointer)
{
    heap_caps_free(pointer);
}

uint64_t evl_port_now_us(void)
{
    return (uint64_t)esp_timer_get_time();
}

void evl_port_yield(void)
{
    vTaskDelay(1);
}
