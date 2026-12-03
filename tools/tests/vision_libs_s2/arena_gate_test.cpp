/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_espdl_arena.h"
#include "freertos/task.h"
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <thread>

static thread_local int task_identity;
extern "C" TaskHandle_t xTaskGetCurrentTaskHandle(void)
{
    return &task_identity;
}

int main()
{
    assert(!evl_espdl_arena_begin(0));
    assert(!evl_espdl_arena_active());
    assert(!evl_espdl_arena_failed());
    assert(evl_espdl_arena_allow(SIZE_MAX, SIZE_MAX));
    evl_espdl_arena_end();
    assert(evl_espdl_arena_begin(64));
    assert(evl_espdl_arena_active());
    assert(evl_espdl_arena_allow(0, 64));
    assert(evl_espdl_arena_allow(64, 0));
    assert(evl_espdl_arena_allow(31, 33));
    std::thread untracked([] {
        assert(!evl_espdl_arena_active());
        evl_espdl_arena_note_allocation_failure();
    });
    untracked.join();
    assert(!evl_espdl_arena_failed());
    evl_espdl_arena_note_allocation_failure();
    assert(evl_espdl_arena_failed());
    evl_espdl_arena_end();
    assert(evl_espdl_arena_begin(64));
    assert(!evl_espdl_arena_failed());
    assert(!evl_espdl_arena_allow(32, 33));
    assert(evl_espdl_arena_failed());
    assert(!evl_espdl_arena_begin(128));
    assert(!evl_espdl_arena_begin(0));
    assert(!evl_espdl_arena_allow(SIZE_MAX, 1));
    assert(!evl_espdl_arena_allow(1, SIZE_MAX));
    std::thread foreign([] {
        assert(!evl_espdl_arena_begin(128));
        assert(evl_espdl_arena_allow(SIZE_MAX, SIZE_MAX));
        assert(!evl_espdl_arena_failed());
        evl_espdl_arena_end();
        assert(!evl_espdl_arena_begin(128));
    });
    foreign.join();
    assert(evl_espdl_arena_failed());
    assert(!evl_espdl_arena_begin(128));
    evl_espdl_arena_end();
    assert(!evl_espdl_arena_failed());
    assert(evl_espdl_arena_begin(SIZE_MAX));
    assert(!evl_espdl_arena_failed());
    assert(evl_espdl_arena_allow(SIZE_MAX, 0));
    assert(evl_espdl_arena_allow(SIZE_MAX - 1, 1));
    assert(!evl_espdl_arena_allow(SIZE_MAX, 1));
    evl_espdl_arena_end();

    for (unsigned round = 0; round < 100; ++round) {
        std::atomic<unsigned> ready{0}, attempted{0}, winners{0};
        std::atomic<bool> start{false};
        auto contend = [&] {
            ready.fetch_add(1);
            while (!start.load()) {
                std::this_thread::yield();
            }
            const bool entered = evl_espdl_arena_begin(32);
            if (entered)
            {
                winners.fetch_add(1);
                assert(!evl_espdl_arena_failed());
                assert(evl_espdl_arena_allow(16, 16));
            }
            attempted.fetch_add(1);
            while (attempted.load() != 2)
            {
                std::this_thread::yield();
            }
            if (entered)
            {
                evl_espdl_arena_end();
            }
        };
        std::thread first(contend), second(contend);
        while (ready.load() != 2) {
            std::this_thread::yield();
        }
        start.store(true);
        first.join();
        second.join();
        assert(winners.load() == 1);
    }
    assert(evl_espdl_arena_begin(1));
    evl_espdl_arena_end();
    puts("VISION_LIBS_S2_ARENA_GATE_PASS");
}
