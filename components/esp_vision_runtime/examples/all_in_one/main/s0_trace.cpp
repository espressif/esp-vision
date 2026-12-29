/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "s0_trace.h"
#include "sdkconfig.h"
#ifdef CONFIG_NATIVE_S0_HEAP_TRACE
#include "esp_heap_trace.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdio>

#if CONFIG_HEAP_TRACING_STACK_DEPTH < 6
#error "S0 diagnostic tracing needs at least six caller frames"
#endif
static heap_trace_record_t records[4096];
static bool tracing;
#endif

void s0_trace_begin(void)
{
#ifdef CONFIG_NATIVE_S0_HEAP_TRACE
    const esp_err_t initialized = heap_trace_init_standalone(records, 4096);
    std::printf("S0_TRACE {\"type\":\"config\",\"init_status\":%d,\"static_bytes\":%zu,\"depth\":%d,\"performance_comparable\":false}\n",
                initialized, sizeof(records), CONFIG_HEAP_TRACING_STACK_DEPTH);
    const esp_err_t started = initialized == ESP_OK ? heap_trace_start(HEAP_TRACE_LEAKS) : initialized;
    tracing = started == ESP_OK;
    if (!tracing) {
        std::printf("S0_TRACE {\"type\":\"error\",\"start_status\":%d}\n", started);
    }
#endif
}

void s0_trace_end(void)
{
#ifdef CONFIG_NATIVE_S0_HEAP_TRACE
    if (!tracing) {
        std::puts("S0_TRACE {\"type\":\"error\",\"reason\":\"not_started\"}");
        return;
    }
    // Allow deferred task cleanup. Keep recording allocations during this wait;
    // stopping before the wait could hide a still-live late allocation.
    vTaskDelay(2);
    const esp_err_t stopped = heap_trace_stop();
    tracing = false;
    heap_trace_summary_t summary = {};
    const esp_err_t summarized = heap_trace_summary(&summary);
    std::printf("S0_TRACE {\"type\":\"summary\",\"stop_status\":%d,\"summary_status\":%d,\"count\":%zu,"
                "\"capacity\":%zu,\"high_water_mark\":%zu,\"overflowed\":%s,\"allocations\":%zu,\"frees\":%zu}\n",
                stopped, summarized, summary.count, summary.capacity, summary.high_water_mark,
                summary.has_overflowed ? "true" : "false", summary.total_allocations, summary.total_frees);
    if (stopped != ESP_OK || summarized != ESP_OK) {
        return;
    }
    for (size_t i = 0; i < summary.count; ++i) {
        heap_trace_record_t record = {};
        const esp_err_t status = heap_trace_get(i, &record);
        // A recorded address may be freed by another task after tracing stops.
        // Read only the trace record; never dereference or inspect that block.
        std::printf("S0_TRACE {\"type\":\"allocation\",\"index\":%zu,\"status\":%d,\"address\":\"%p\",\"bytes\":%zu,\"freed\":%s,\"allocated_by\":[",
                    i, status, record.address, record.size, record.freed ? "true" : "false");
        for (int frame = 0; frame < CONFIG_HEAP_TRACING_STACK_DEPTH; ++frame) {
            std::printf("%s\"%p\"", frame ? "," : "", record.alloced_by[frame]);
        }
        std::puts("]}");
    }
#endif
}
