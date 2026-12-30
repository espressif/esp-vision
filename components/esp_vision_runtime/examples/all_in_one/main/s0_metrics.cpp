/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "s0_metrics.h"

#include <cinttypes>
#include <cstdio>
#include <cstring>
#include "sdkconfig.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if !configUSE_TRACE_FACILITY || !configGENERATE_RUN_TIME_STATS
#error "S0 metrics require FreeRTOS trace facility and runtime statistics"
#endif
#if !CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER
#error "S0 runtime counters require the 1 MHz ESP timer"
#endif

namespace {
constexpr size_t task_capacity = 64;
constexpr size_t label_capacity = 96;
struct TaskSample {
    TaskStatus_t status[task_capacity];
    char names[task_capacity][configMAX_TASK_NAME_LEN];
    UBaseType_t count;
    UBaseType_t expected;
    configRUN_TIME_COUNTER_TYPE clock;
    int64_t begin_us;
    int64_t end_us;
    bool complete;
};
struct HeapSample {
    multi_heap_info_t internal;
    multi_heap_info_t spiram;
    multi_heap_info_t internal_dma;
};
struct Measurement {
    TaskSample before;
    TaskSample after;
    HeapSample heap_before;
    HeapSample heap_after;
    char phase[label_capacity];
    char case_name[label_capacity];
    int iteration;
    int64_t begin_us;
    bool active;
    bool initialized;
};
static Measurement sample;

void json_string(const char *value)
{
    std::putchar('"');
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(value ? value : ""); *p; ++p) {
        if (*p == '"' || *p == '\\') {
            std::putchar('\\');
            std::putchar(*p);
        } else if (*p < 0x20) {
            std::printf("\\u%04x", static_cast<unsigned>(*p));
        } else {
            std::putchar(*p);
        }
    }
    std::putchar('"');
}

void prefix(const char *kind, const char *phase, const char *case_name, int iteration)
{
    std::printf("S0_METRIC {\"kind\":");
    json_string(kind);
    std::printf(",\"phase\":");
    json_string(phase);
    std::printf(",\"case\":");
    json_string(case_name);
    std::printf(",\"iteration\":%d", iteration);
}

void error(const char *reason)
{
    std::printf("S0_METRIC {\"kind\":\"measurement_error\",\"reason\":");
    json_string(reason);
    std::puts("}");
}

void capture_heap(HeapSample &heap)
{
    heap_caps_get_info(&heap.internal, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    heap_caps_get_info(&heap.spiram, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    heap_caps_get_info(&heap.internal_dma, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
}

void print_pool(const char *name, const multi_heap_info_t &heap)
{
    std::printf(",\"%s\":{\"free_bytes\":%zu,\"largest_free_bytes\":%zu,"
                "\"minimum_free_bytes\":%zu,\"allocated_bytes\":%zu}", name,
                heap.total_free_bytes, heap.largest_free_block,
                heap.minimum_free_bytes, heap.total_allocated_bytes);
}

void print_heap(const HeapSample &heap, const char *phase, const char *case_name,
                int iteration, const char *scope)
{
    prefix("heap", phase, case_name, iteration);
    std::printf(",\"minimum_scope\":");
    json_string(scope);
    std::printf(",\"minimum_kind\":\"sum_of_region_low_watermarks\","
                "\"exact_peak_available\":false,\"allocation_trace\":false,"
                "\"dma_pool_overlaps_internal_do_not_sum\":true");
    print_pool("internal_8bit", heap.internal);
    print_pool("spiram_8bit", heap.spiram);
    print_pool("internal_dma", heap.internal_dma);
    std::puts("}");
}

void capture_tasks(TaskSample &tasks)
{
    tasks.begin_us = esp_timer_get_time();
    tasks.expected = uxTaskGetNumberOfTasks();
    tasks.clock = 0;
    tasks.count = uxTaskGetSystemState(tasks.status, task_capacity, &tasks.clock);
    tasks.complete = tasks.count != 0 && tasks.expected <= task_capacity;
    for (UBaseType_t i = 0; i < tasks.count; ++i) {
        // Task name pointers can become invalid after unload deletes the worker.
        std::snprintf(tasks.names[i], sizeof(tasks.names[i]), "%s", tasks.status[i].pcTaskName);
    }
    tasks.end_us = esp_timer_get_time();
}

const TaskStatus_t *find_task(const TaskSample &tasks, const TaskStatus_t &task)
{
    for (UBaseType_t i = 0; i < tasks.count; ++i) {
        if (tasks.status[i].xHandle == task.xHandle && tasks.status[i].xTaskNumber == task.xTaskNumber) {
            return &tasks.status[i];
        }
    }
    return nullptr;
}

size_t configured_stack(const char *name)
{
    if (std::strcmp(name, "vision_runtime") == 0) {
        return 8192;
    }
    if (std::strcmp(name, "main") == 0) {
        return CONFIG_ESP_MAIN_TASK_STACK_SIZE;
    }
    return 0;
}

void print_tasks(const TaskSample &tasks, const TaskSample *before,
                 const char *phase, const char *case_name, int iteration)
{
    prefix("tasks", phase, case_name, iteration);
    std::printf(",\"capacity\":%zu,\"count\":%u,\"expected\":%u,\"complete\":%s,"
                "\"capture_begin_us\":%" PRId64 ",\"capture_end_us\":%" PRId64 ","
                "\"clock_counter\":%" PRIu64 ",\"tasks\":[", task_capacity,
                static_cast<unsigned>(tasks.count), static_cast<unsigned>(tasks.expected),
                tasks.complete ? "true" : "false", tasks.begin_us, tasks.end_us,
                static_cast<uint64_t>(tasks.clock));
    for (UBaseType_t i = 0; i < tasks.count; ++i) {
        const TaskStatus_t &task = tasks.status[i];
        const TaskStatus_t *old = before ? find_task(*before, task) : nullptr;
        const bool valid = old && before->complete && tasks.complete &&
                           tasks.clock >= before->clock && task.ulRunTimeCounter >= old->ulRunTimeCounter;
        const size_t stack = configured_stack(tasks.names[i]);
        std::printf("%s{\"id\":%u,\"handle\":\"%p\",\"name\":", i ? "," : "",
                    static_cast<unsigned>(task.xTaskNumber), static_cast<void *>(task.xHandle));
        json_string(tasks.names[i]);
        std::printf(",\"runtime_counter\":%" PRIu64 ",\"runtime_delta_valid\":%s,\"runtime_delta_us\":",
                    static_cast<uint64_t>(task.ulRunTimeCounter), valid ? "true" : "false");
        if (valid) {
            std::printf("%" PRIu64, static_cast<uint64_t>(task.ulRunTimeCounter - old->ulRunTimeCounter));
        } else {
            std::printf("null");
        }
        std::printf(",\"stack_min_free_bytes\":%u,\"configured_stack_known\":%s,\"configured_stack_bytes\":%zu,"
                    "\"priority\":%u,\"state\":%d,\"affinity_core\":",
                    static_cast<unsigned>(task.usStackHighWaterMark), stack ? "true" : "false", stack,
                    static_cast<unsigned>(task.uxCurrentPriority), static_cast<int>(task.eCurrentState));
#if configTASKLIST_INCLUDE_COREID == 1
        std::printf("%d", static_cast<int>(task.xCoreID));
#else
        std::printf("null");
#endif
        std::putchar('}');
    }
    std::puts("]}");
}
} // namespace

extern "C" void s0_metrics_init(void)
{
    if (sample.initialized) {
        return;
    }
    sample.initialized = true;
    std::printf("S0_METRIC {\"kind\":\"measurement_config\",\"static_buffer_bytes\":%zu,"
                "\"task_capacity\":%zu,\"cpu_cores\":%d,\"runtime_counter_hz\":1000000,"
                "\"runtime_counter_bits\":%zu,\"stack_watermark_unit\":\"bytes\","
                "\"counter_accounting\":\"context_switch_accumulated_not_instantaneous\","
                "\"isr_time_separated\":false,\"heap_minimum_exact_peak\":false,"
                "\"cpu_acceptance_requires_stable_task_set_and_long_window\":true,"
                "\"short_phase_cpu_percentile_supported\":false,"
                "\"sampling_overhead_included_in_counter_window\":true}\n",
                sizeof(sample), task_capacity, configNUMBER_OF_CORES, sizeof(configRUN_TIME_COUNTER_TYPE) * 8);
    std::fflush(stdout);
}

extern "C" bool s0_phase_begin(const char *phase, const char *case_name, int iteration)
{
    if (!sample.initialized || sample.active) {
        error("phase_requires_init_and_no_active_phase");
        return false;
    }
    if ((phase && std::strlen(phase) >= label_capacity) ||
            (case_name && std::strlen(case_name) >= label_capacity)) {
        error("phase_label_too_long");
        return false;
    }
    std::snprintf(sample.phase, sizeof(sample.phase), "%s", phase ? phase : "");
    std::snprintf(sample.case_name, sizeof(sample.case_name), "%s", case_name ? case_name : "");
    sample.iteration = iteration;
    capture_tasks(sample.before);
    if (heap_caps_monitor_local_minimum_free_size_start() != ESP_OK) {
        error("local_minimum_monitor_already_active");
        return false;
    }
    capture_heap(sample.heap_before);
    sample.active = true;
    sample.begin_us = esp_timer_get_time();
    return true;
}

extern "C" void s0_phase_end(void)
{
    const int64_t end_us = esp_timer_get_time();
    if (!sample.active) {
        error("phase_end_without_begin");
        return;
    }
    capture_heap(sample.heap_after);
    const esp_err_t monitor_stop = heap_caps_monitor_local_minimum_free_size_stop();
    capture_tasks(sample.after);
    sample.active = false;
    bool same_tasks = sample.before.complete && sample.after.complete && sample.before.count == sample.after.count;
    for (UBaseType_t i = 0; i < sample.after.count && same_tasks; ++i) {
        same_tasks = find_task(sample.before, sample.after.status[i]) != nullptr;
    }
    prefix("phase", sample.phase, sample.case_name, sample.iteration);
    std::printf(",\"begin_us\":%" PRId64 ",\"end_us\":%" PRId64 ",\"elapsed_us\":%" PRId64 ","
                "\"task_set_unchanged\":%s,\"counter_window_begin_us\":%" PRId64 ","
                "\"counter_window_end_us\":%" PRId64 ",\"heap_monitor_stop_ok\":%s}\n",
                sample.begin_us, end_us, end_us - sample.begin_us, same_tasks ? "true" : "false",
                sample.before.begin_us, sample.after.end_us, monitor_stop == ESP_OK ? "true" : "false");
    print_heap(sample.heap_before, sample.phase, sample.case_name, sample.iteration, "phase_start");
    print_heap(sample.heap_after, sample.phase, sample.case_name, sample.iteration, "phase_local");
    print_tasks(sample.before, nullptr, sample.phase, sample.case_name, sample.iteration);
    print_tasks(sample.after, &sample.before, sample.phase, sample.case_name, sample.iteration);
}

extern "C" void s0_snapshot(const char *phase, const char *case_name, int iteration)
{
    if (!sample.initialized || sample.active) {
        error("snapshot_requires_init_and_no_active_phase");
        return;
    }
    capture_heap(sample.heap_after);
    print_heap(sample.heap_after, phase, case_name, iteration, "since_boot");
}

extern "C" void s0_tasks_snapshot(const char *phase, const char *case_name, int iteration)
{
    if (!sample.initialized || sample.active) {
        error("snapshot_requires_init_and_no_active_phase");
        return;
    }
    capture_tasks(sample.after);
    print_tasks(sample.after, nullptr, phase, case_name, iteration);
}
