/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
// Unmodified Libs, separate Kconfig builds with PPA_SRM off/on. The
// optional third (traced) build verifies successful driver returns only.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vision_libs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if CONFIG_ESP_VISION_LIBS_PPA_SRM
#include "../../../../components/esp_vision_libs/src/backends/ppa/evl_ppa.h"
#define ARM "B"
#else
#define ARM "A"
#endif

#define CHECK(test) do { if (!(test)) { printf("ACCEL_FAIL line=%d %s\n", __LINE__, #test); abort(); } } while (0)

#if VISION_P4_RESOURCE_TRACE
#include "driver/ppa.h"
static int completed;
esp_err_t __real_ppa_do_scale_rotate_mirror(ppa_client_handle_t, const ppa_srm_oper_config_t *);
esp_err_t __wrap_ppa_do_scale_rotate_mirror(ppa_client_handle_t client, const ppa_srm_oper_config_t *config)
{
    esp_err_t ret = __real_ppa_do_scale_rotate_mirror(client, config);
    completed += ret == ESP_OK;
    return ret;
}
enum { TRACE = 1, SOAK = 1000 };
#else
enum { TRACE = 0, SOAK = 100 };
#endif

enum { W = 320, H = 240, GUARD = 128, PREHEAT = 3, N = 50, STACK = 16384 };
typedef struct {
    const char *name;
    unsigned bytes;
    unsigned bits;
} example_t;
#define SRM(bits) {"srm.gray." #bits, 1, bits}, {"srm.rgb." #bits, 2, bits}
static const example_t cases[] = {
    SRM(1), SRM(3), SRM(4), SRM(5), SRM(6), SRM(7), {"srm.released", 2, 5},
};
static uint8_t *buffers[4];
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

static unsigned prepare(const example_t *test, unsigned width, unsigned height)
{
    unsigned hash = 2166136261U;
    const unsigned step = test->bytes;
    const unsigned bytes = W * H * step;
    for (unsigned i = 0; i < 4; i++) {
        memset(buffers[i] - GUARD, 0xa7, GUARD);
        memset(buffers[i] + bytes, 0xa7, GUARD);
    }
    for (unsigned i = 0; i < bytes; i++) {
        buffers[0][i] = (i * 71U + i / 13U + 17U * (i >> 10)) & 255U;
    }
    for (unsigned y = 0; y < height; y++) {
        for (unsigned x = 0; x < width; x++) {
            unsigned sx = test->bits & 4 ? y : x;
            unsigned sy = test->bits & 4 ? x : y;
            sx = test->bits & 1 ? W - 1 - sx : sx;
            sy = test->bits & 2 ? H - 1 - sy : sy;
            for (unsigned c = 0; c < step; c++) {
                uint8_t byte = buffers[0][(sy * W + sx) * step + c];
                buffers[1][(y * width + x) * step + c] = byte;
                hash = (hash ^ byte) * 16777619U;
            }
        }
    }
    return hash;
}

static void validate(size_t bytes)
{
    CHECK(!memcmp(buffers[0], buffers[2], bytes));
    CHECK(!memcmp(buffers[1], buffers[3], bytes));
    for (unsigned i = 0; i < 4; i++) {
        for (int j = 0; j < GUARD; j++) {
            CHECK(buffers[i][j - GUARD] == 0xa7 && buffers[i][bytes + j] == 0xa7);
        }
    }
}

static void measure(void *arg)
{
    const example_t *test = arg;
    const unsigned step = test->bytes;
    const unsigned bytes = W * H * step;
    const unsigned width = test->bits & 4 ? H : W;
    const unsigned height = test->bits & 4 ? W : H;
    const unsigned hash = prepare(test, width, height);
    const esp_vision_libs_pixel_format_t format = step == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE;
    const esp_vision_libs_image_view_t src = {buffers[2], bytes, W, H, W * step, format};
    esp_vision_libs_image_buffer_t dst = {buffers[3], bytes, width, height, width * step, format};
    const esp_vision_libs_transform_config_t cfg = {
        .x_scale = 1, .y_scale = 1, .alpha = 255, .rgb_channel = -1, .black_background = true,
        .mirror_x = test->bits & 1, .mirror_y = test->bits & 2, .transpose = test->bits & 4,
    };
    const esp_vision_libs_context_config_t limits = {
        .workspace_psram_bytes = 65536, .persistent_internal_limit = SIZE_MAX,
        .persistent_psram_limit = SIZE_MAX, .total_peak_internal_limit = SIZE_MAX,
        .total_peak_psram_limit = SIZE_MAX,
    };
    const memory_t base = snapshot();
    esp_vision_libs_context_t ctx = NULL;
    CHECK(!esp_vision_libs_context_create(&limits, &ctx));
    memcpy(buffers[2], buffers[0], bytes);
    if (!strcmp(test->name, "srm.released")) {
#if CONFIG_ESP_VISION_LIBS_PPA_SRM
        evl_ppa_camera_reserve();
#endif
        CHECK(!esp_vision_libs_image_transform(ctx, &src, NULL, &cfg, &dst));
        validate(bytes);
#if CONFIG_ESP_VISION_LIBS_PPA_SRM
        evl_ppa_camera_release(true);
#endif
    }
    int times[N], first = 0;
    int hits = -1;
#if VISION_P4_RESOURCE_TRACE
    CHECK(!completed);
#endif
    memory_t cold, cold_peak = {0}, steady = {0};
    ESP_ERROR_CHECK(heap_caps_monitor_local_minimum_free_size_start());
    cold = snapshot();
    unsigned stack_before = uxTaskGetStackHighWaterMark(NULL);
    for (int i = -PREHEAT; i < N; i++) {
        memcpy(buffers[2], buffers[0], bytes);
        memset(buffers[3], 0x39 + i, bytes);
        int64_t t = esp_timer_get_time();
        int ret = esp_vision_libs_image_transform(ctx, &src, NULL, &cfg, &dst);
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
        validate(bytes);
        if (!(i % 8)) {
            vTaskDelay(1);
        }
    }
    ESP_ERROR_CHECK(heap_caps_monitor_local_minimum_free_size_start());
    const memory_t loop = snapshot();
    for (int i = 0; i < SOAK; i++) {
        const unsigned probe = i * 5171U % bytes;
        buffers[3][probe] ^= 255;
        CHECK(!esp_vision_libs_image_transform(ctx, &src, NULL, &cfg, &dst));
        CHECK(buffers[3][probe] == buffers[1][probe]);
        if (!(i % 32) || i == SOAK - 1) {
            validate(bytes);
            vTaskDelay(1);
        }
    }
    const memory_t loop_peak = peak(loop);
    ESP_ERROR_CHECK(heap_caps_monitor_local_minimum_free_size_stop());
    const unsigned stack_after = uxTaskGetStackHighWaterMark(NULL);
    const memory_t end = snapshot();
    esp_vision_libs_memory_info_t mem;
    CHECK(!esp_vision_libs_context_get_memory_info(ctx, &mem));
#if VISION_P4_RESOURCE_TRACE
    hits = completed;
    CHECK(completed == SOAK + PREHEAT + N);
    completed = 0;
#endif
    CHECK(!esp_vision_libs_context_destroy(&ctx));
    const memory_t destroyed = snapshot();
#if CONFIG_ESP_VISION_LIBS_PPA_SRM
    // The driver's client is intentionally retained across calls, not owned
    // by the context. Force the normal camera handoff to measure its release.
    evl_ppa_camera_reserve();
    evl_ppa_camera_release(true);
    CHECK(!mem.accounting_complete);
#else
    CHECK(mem.accounting_complete);
#endif
    const memory_t released = snapshot();
    qsort(times, N, sizeof(int), compare);
    printf("RES name=%s arm=%s hash=%08x n=%d warmup=%d soak=%d hits=%d cold=%d p50=%d p95=%d "
           "stack_before=%u stack_free=%u stack_peak=%u complete=%d wi=%zu wp=%zu exact=1 guard=1\n",
           test->name, ARM, hash, N, PREHEAT, SOAK, hits, first, times[24], times[47], stack_before, stack_after,
           STACK - stack_after, mem.accounting_complete, mem.workspace_internal_high_water, mem.workspace_psram_high_water);
    printf("MEM name=%s arm=%s base_i=%zu base_p=%zu begin_i=%zu begin_p=%zu cold_i=%zu cold_p=%zu "
           "steady_i=%zu steady_p=%zu peak_i=%zu peak_p=%zu end_i=%zu end_p=%zu max_i=%zu max_p=%zu "
           "destroy_i=%zu destroy_p=%zu release_i=%zu release_p=%zu largest_i=%zu largest_p=%zu\n",
           test->name, ARM, base.internal, base.psram, cold.internal, cold.psram, cold_peak.internal, cold_peak.psram,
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
    printf("RESOURCE_BEGIN arm=%s trace=%d stack=%d speed=%d\n", ARM, TRACE, STACK, CONFIG_SPIRAM_SPEED);
    for (unsigned i = 0; i < 4; i++) {
        buffers[i] = heap_caps_aligned_alloc(GUARD, W * H * 2 + GUARD * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        CHECK(buffers[i]);
        buffers[i] += GUARD;
    }
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        // A fresh statically allocated stack gives each case its own high
        // water mark. Pin both tasks to the same core before recycling it.
        TaskHandle_t task = xTaskCreateStaticPinnedToCore(measure, "resource", STACK, (void *)&cases[i],
                                                          uxTaskPriorityGet(NULL) + 1, stack, &worker, xPortGetCoreID());
        CHECK(task);
        CHECK(ulTaskNotifyTake(pdTRUE, portMAX_DELAY));
        vTaskDelete(task);
    }
    for (unsigned i = 0; i < 4; i++) {
        free(buffers[i] - GUARD);
    }
    CHECK(heap_caps_check_integrity_all(true));
    printf("ACCEL_PASS\n");
}
