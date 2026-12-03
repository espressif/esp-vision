/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once
#include <climits>
#include <cstddef>
#include <cstdint>

/* ESP-DL's staged API executes consecutive partitions of the same graph. Keep
 * long synchronous runs cooperative without adding a delay to short runs.
 * The size bound also protects the backend's signed stage multiplication. */
template <typename Graph, typename Mode, typename Clock, typename Yield>
static inline void evl_espdl_run_cooperative(Graph *graph, Mode mode, size_t modules, Clock now, Yield yield)
{
    constexpr int stages = 32;
    constexpr uint64_t interval_us = 250000;
    if (modules > size_t(INT_MAX / stages)) {
        graph->run(mode);
        return;
    }
    uint64_t last_yield = now();
    for (int i = 0; i < stages; ++i) {
        graph->run(stages, i, mode);
        if (i + 1 < stages && now() - last_yield >= interval_us) {
            yield();
            last_yield = now();
        }
    }
}
