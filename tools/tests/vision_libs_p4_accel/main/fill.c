/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
// Matches python_ppa.py production fills. Keep linker wrappers out of both timed builds.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vision_libs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if CONFIG_ESP_VISION_LIBS_PPA_FILL
#include "../../../../components/esp_vision_libs/src/backends/ppa/evl_ppa.h"
#define PPA 1
#else
#define PPA 0
#endif

#define CHECK(test) do { if (!(test)) { printf("ACCEL_FAIL line=%d %s\n", __LINE__, #test); abort(); } } while (0)

#if CONFIG_ESP_VISION_LIBS_DRAW_FILL_PIE
#define PIE 1
#else
#define PIE 0
#endif

#if VISION_P4_FILL_TRACE
static unsigned ppa_hits, pie_rows, pie_bytes;
#if CONFIG_ESP_VISION_LIBS_PPA_FILL
#include "driver/ppa.h"
esp_err_t __real_ppa_do_fill(ppa_client_handle_t, const ppa_fill_oper_config_t *);
esp_err_t __wrap_ppa_do_fill(ppa_client_handle_t client, const ppa_fill_oper_config_t *config)
{
    esp_err_t ret = __real_ppa_do_fill(client, config);
    ppa_hits += ret == ESP_OK;
    return ret;
}
#endif
#if CONFIG_ESP_VISION_LIBS_DRAW_FILL_PIE
void __real_evl_pie_fill_bytes(uint8_t *, size_t, uint32_t);
void __wrap_evl_pie_fill_bytes(uint8_t *out, size_t bytes, uint32_t word)
{
    __real_evl_pie_fill_bytes(out, bytes, word);
    pie_rows++;
    pie_bytes += bytes;
}
#endif
enum { TRACE = 1, SOAK = 1000 };
#else
enum { TRACE = 0, SOAK = 100 };
#endif

enum { CAPACITY = 480 * 480 * 2, GUARD = 128, PREHEAT = 3, N = 100, STACK = 16384 };
typedef struct {
    const char *name;
    unsigned width, height, step, offset;
    esp_vision_libs_rect_t rect;
} example_t;
static const example_t cases[] = {
    {"gray.320.small", 320, 240, 1, 0, {0, 0, 160, 48}},
    {"rgb.320.small", 320, 240, 2, 0, {0, 0, 160, 48}},
    {"gray.320.full", 320, 240, 1, 0, {0, 0, 320, 240}},
    {"rgb.320.full", 320, 240, 2, 0, {0, 0, 320, 240}},
    {"rgb.320.strip", 320, 240, 2, 0, {7, 0, 294, 240}},
    {"rgb.320.dst2", 320, 240, 2, 2, {0, 0, 320, 240}},
    {"rgb.480.full", 480, 480, 2, 0, {0, 0, 480, 480}},
    {"gray.640.full", 640, 480, 1, 0, {0, 0, 640, 480}},
    {"gray.640.dst2", 640, 480, 1, 2, {0, 0, 640, 480}},
    {"gray.640.roi", 640, 576, 1, 0, {16, 3, 608, 568}},
    {"gray.640.square", 640, 640, 1, 0, {0, 0, 640, 640}},
    // Above both PPA size thresholds, offset buffers must still bypass DMA.
    {"rgb.480.dst2", 480, 480, 2, 2, {0, 0, 480, 480}},
    {"gray.640.square2", 640, 640, 1, 2, {0, 0, 640, 640}},
    // A byte-short span and a halfword-misaligned RGB565 row must stay scalar.
    {"gray.320.short2", 320, 240, 1, 2, {0, 0, 63, 48}},
    {"rgb.320.short2", 320, 240, 2, 2, {0, 0, 31, 48}},
    {"rgb.320.odd", 320, 240, 2, 1, {0, 0, 160, 48}},
    // Tight packing must not turn sub-threshold rows into one long PIE fill.
    {"gray.63.packed2", 63, 48, 1, 2, {0, 0, 63, 48}},
    {"rgb.31.packed2", 31, 48, 2, 2, {0, 0, 31, 48}},
    {"gray.64.packed2", 64, 48, 1, 2, {0, 0, 64, 48}},
    {"rgb.32.packed2", 32, 48, 2, 2, {0, 0, 32, 48}},
};
static uint8_t *buffers[3];
static TaskHandle_t controller;
static StaticTask_t worker;
static StackType_t stack[STACK / sizeof(StackType_t)] __attribute__((aligned(16)));

typedef struct {
    size_t internal, psram, largest_internal, largest_psram;
} memory_t;

static memory_t snapshot(void)
{
    return (memory_t) {
        heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                                heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)
    };
}

static memory_t peak(memory_t start)
{
    return (memory_t) {
        .internal = start.internal - heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
        .psram = start.psram - heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM),
    };
}

static int compare(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static unsigned prepare(const example_t *test, uint8_t *out, unsigned bytes)
{
    const unsigned width = test->width, step = test->step;
    const esp_vision_libs_rect_t r = test->rect;
    CHECK(bytes <= CAPACITY && test->offset <= 2);
    CHECK(((uintptr_t)out % GUARD) == test->offset);
    memset(out - GUARD, 0xa7, GUARD);
    memset(out + bytes, 0xa7, GUARD);
    for (unsigned i = 0; i < bytes; i++) {
        const unsigned j = i % 2039U;
        buffers[0][i] = ((j * 53U) ^ (j >> 2) ^ (j / width * 23U)) & 255U;
    }
    memcpy(buffers[1], buffers[0], bytes);
    for (unsigned y = 0; y < r.height; y++) {
        for (unsigned x = 0; x < r.width; x++) {
            unsigned i = ((r.y + y) * width + r.x + x) * step;
            buffers[1][i] = step == 1 ? 117 : 0x67;
            if (step == 2) {
                buffers[1][i + 1] = 0x39;
            }
        }
    }
    unsigned hash = 2166136261U;
    for (unsigned i = 0; i < bytes; i++) {
        hash = (hash ^ buffers[1][i]) * 16777619U;
    }
    return hash;
}

static void validate(const uint8_t *out, unsigned bytes)
{
    CHECK(!memcmp(buffers[1], out, bytes));
    for (int j = 0; j < GUARD; j++) {
        CHECK(out[j - GUARD] == 0xa7 && out[bytes + j] == 0xa7);
    }
}

static void measure(void *arg)
{
    const example_t *test = arg;
    const unsigned step = test->step, width = test->width, height = test->height;
    const unsigned bytes = width * height * step;
    uint8_t *out = buffers[2] + test->offset;
    const unsigned hash = prepare(test, out, bytes);
    const esp_vision_libs_pixel_format_t format = step == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE;
    esp_vision_libs_image_buffer_t dst = {out, bytes, width, height, width * step, format};
    const uint8_t gray = step == 1 ? 117 : 57;
    const esp_vision_libs_draw_config_t draw = {
        .color = {gray, step == 1 ? 117 : 44, gray}, .thickness = 1, .fill = true,
    };
    const esp_vision_libs_context_config_t limits = {
        .workspace_psram_bytes = 65536, .persistent_internal_limit = SIZE_MAX,
        .persistent_psram_limit = SIZE_MAX, .total_peak_internal_limit = SIZE_MAX,
        .total_peak_psram_limit = SIZE_MAX,
    };
    const memory_t base = snapshot();
    esp_vision_libs_context_t ctx = NULL;
    CHECK(!esp_vision_libs_context_create(&limits, &ctx));
    int times[N], first = 0;
#if VISION_P4_FILL_TRACE
    ppa_hits = pie_rows = pie_bytes = 0;
#endif
    memory_t cold, cold_peak = {0}, steady = {0};
    ESP_ERROR_CHECK(heap_caps_monitor_local_minimum_free_size_start());
    cold = snapshot();
    unsigned stack_before = uxTaskGetStackHighWaterMark(NULL);
    for (int i = -PREHEAT; i < N; i++) {
        memcpy(out, buffers[0], bytes);
        int64_t t = esp_timer_get_time();
        int ret = esp_vision_libs_draw_rectangle(ctx, &dst, &test->rect, &draw);
        int us = esp_timer_get_time() - t;
        CHECK(!ret);
        if (i == -PREHEAT) {
            first = us;
            cold_peak = peak(cold);
            ESP_ERROR_CHECK(heap_caps_monitor_local_minimum_free_size_stop());
        }
        if (!i) {
            steady = snapshot();
        }
        if (i >= 0) {
            times[i] = us;
        }
        validate(out, bytes);
        if (!(i % 8)) {
            vTaskDelay(1);
        }
    }
    ESP_ERROR_CHECK(heap_caps_monitor_local_minimum_free_size_start());
    const memory_t loop = snapshot();
    for (int i = 0; i < SOAK; i++) {
        const esp_vision_libs_rect_t r = test->rect;
        const unsigned probe = ((r.y + i % r.height) * width + r.x + i % r.width) * step;
        out[probe] ^= 255;
        CHECK(!esp_vision_libs_draw_rectangle(ctx, &dst, &test->rect, &draw));
        CHECK(out[probe] == buffers[1][probe]);
        if (!(i % 32) || i == SOAK - 1) {
            validate(out, bytes);
            vTaskDelay(1);
        }
    }
    const memory_t loop_peak = peak(loop);
    ESP_ERROR_CHECK(heap_caps_monitor_local_minimum_free_size_stop());
    const unsigned stack_after = uxTaskGetStackHighWaterMark(NULL);
    const memory_t end = snapshot();
    esp_vision_libs_memory_info_t mem;
    CHECK(!esp_vision_libs_context_get_memory_info(ctx, &mem));
    CHECK(!esp_vision_libs_context_destroy(&ctx));
    const memory_t destroyed = snapshot();
#if CONFIG_ESP_VISION_LIBS_PPA_FILL
    // The driver's client is intentionally retained across calls, not owned
    // by the context. Force the normal camera handoff to measure its release.
    evl_ppa_camera_reserve();
    evl_ppa_camera_release(true);
#endif
    const memory_t released = snapshot();
    qsort(times, N, sizeof(int), compare);
    printf("FILL name=%s hash=%08x n=%d warmup=%d soak=%d cold=%d p50=%d p95=%d "
           "stack_before=%u stack_free=%u stack_peak=%u complete=%d wi=%zu wp=%zu exact=1 guard=1\n",
           test->name, hash, N, PREHEAT, SOAK, first, times[N / 2 - 1], times[N * 95 / 100 - 1],
           stack_before, stack_after, STACK - stack_after, mem.accounting_complete, mem.workspace_internal_high_water,
           mem.workspace_psram_high_water);
#if VISION_P4_FILL_TRACE
    printf("HITS name=%s calls=%u ppa=%u pie_rows=%u pie_bytes=%u\n",
           test->name, PREHEAT + N + SOAK, ppa_hits, pie_rows, pie_bytes);
#endif
    printf("MEM name=%s base_i=%zu base_p=%zu begin_i=%zu begin_p=%zu cold_i=%zu cold_p=%zu "
           "steady_i=%zu steady_p=%zu peak_i=%zu peak_p=%zu end_i=%zu end_p=%zu max_i=%zu max_p=%zu "
           "destroy_i=%zu destroy_p=%zu release_i=%zu release_p=%zu largest_i=%zu largest_p=%zu\n",
           test->name, base.internal, base.psram, cold.internal, cold.psram, cold_peak.internal, cold_peak.psram,
           steady.internal, steady.psram, loop_peak.internal, loop_peak.psram, end.internal, end.psram,
           end.largest_internal, end.largest_psram, destroyed.internal, destroyed.psram, released.internal,
           released.psram, released.largest_internal, released.largest_psram);
    xTaskNotifyGive(controller);
    vTaskSuspend(NULL);
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(1800));
    controller = xTaskGetCurrentTaskHandle();
    printf("FILL_BEGIN ppa=%d pie=%d trace=%d stack=%d speed=%d\n", PPA, PIE, TRACE, STACK, CONFIG_SPIRAM_SPEED);
    for (unsigned i = 0; i < 3; i++) {
        buffers[i] = heap_caps_aligned_alloc(GUARD, CAPACITY + GUARD * 2 + 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        CHECK(buffers[i]);
        buffers[i] += GUARD;
    }
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        // A fresh statically allocated stack gives each case its own high
        // water mark. Pin both tasks to the same core before recycling it.
        TaskHandle_t task = xTaskCreateStaticPinnedToCore(measure, "fill", STACK, (void *)&cases[i],
                                                          uxTaskPriorityGet(NULL) + 1, stack, &worker, xPortGetCoreID());
        CHECK(task);
        CHECK(ulTaskNotifyTake(pdTRUE, portMAX_DELAY));
        vTaskDelete(task);
    }
    for (unsigned i = 0; i < 3; i++) {
        free(buffers[i] - GUARD);
    }
    CHECK(heap_caps_check_integrity_all(true));
    printf("ACCEL_PASS\n");
}
