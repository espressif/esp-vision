/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_espdl_arena.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <atomic>
#ifdef ESP_PLATFORM
#include "esp_log.h"
#endif

static std::atomic_flag busy = ATOMIC_FLAG_INIT;
static std::atomic<TaskHandle_t> owner{nullptr};
static size_t arena_limit;
static bool failed;

bool evl_espdl_arena_begin(size_t limit)
{
    TaskHandle_t task = xTaskGetCurrentTaskHandle();
    if (!limit || !task || busy.test_and_set(std::memory_order_acquire)) {
        return false;
    }
    arena_limit = limit;
    failed = false;
    owner.store(task, std::memory_order_release);
    return true;
}

bool evl_espdl_arena_active(void)
{
    TaskHandle_t task = xTaskGetCurrentTaskHandle();
    return task && owner.load(std::memory_order_acquire) == task;
}

bool evl_espdl_arena_allow(size_t internal_size, size_t psram_size)
{
    if (!evl_espdl_arena_active()) {
        return true;
    }
    if (internal_size > arena_limit || psram_size > arena_limit - internal_size) {
        failed = true;
#ifdef ESP_PLATFORM
        ESP_LOGW("vision_libs", "ESP-DL arena limit %zu B exceeded (internal %zu B, PSRAM %zu B)",
                 arena_limit, internal_size, psram_size);
#endif
        return false;
    }
    return true;
}

void evl_espdl_arena_note_allocation_failure(void)
{
    if (evl_espdl_arena_active()) {
        failed = true;
    }
}

bool evl_espdl_arena_failed(void)
{
    return evl_espdl_arena_active() && failed;
}

void evl_espdl_arena_end(void)
{
    if (evl_espdl_arena_active()) {
        owner.store(nullptr, std::memory_order_release);
        busy.clear(std::memory_order_release);
    }
}
