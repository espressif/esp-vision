/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_vision_libs.h"
#include "driver/ppa.h"
#include "esp_heap_caps.h"
#include "esp_cache.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void evtest_reset(int);
extern unsigned evtest_mask(void);
extern unsigned evtest_hits(void);
#define REQUIRE(test) do { if (!(test)) { printf("ACCEL_FAIL line=%d %s\n", __LINE__, #test); abort(); } } while (0)
enum { N = 30, CAPACITY = 640 * 480 * 2, LINE = 128 };
enum { TOTAL, WRITEBACK, INVALIDATE, POST, DRIVER, READ, CALLS, WBYTES, IBYTES, PBYTES, FIELDS };
static int tracing, in_driver, current[FIELDS];
static int samples[4][FIELDS][N];
static uint8_t *buf[4];

static volatile unsigned sink;

esp_err_t __real_esp_cache_msync(void *, size_t, int);
esp_err_t __wrap_esp_cache_msync(void *ptr, size_t bytes, int flags)
{
    // Exclude small internal DMA descriptors from the image-window totals.
    if (!tracing || bytes < 4096) {
        return __real_esp_cache_msync(ptr, bytes, flags);
    }
    int64_t t = esp_timer_get_time();
    esp_err_t result = __real_esp_cache_msync(ptr, bytes, flags);
    const unsigned field = !in_driver ? POST :
                           (flags & ESP_CACHE_MSYNC_FLAG_DIR_M2C) ? INVALIDATE : WRITEBACK;
    current[field] += esp_timer_get_time() - t;
    current[WBYTES + field - WRITEBACK] += bytes;
    REQUIRE(result == ESP_OK);
    return result;
}

#define TIMER(fn, type) \
    esp_err_t __real_ ## fn(ppa_client_handle_t, const type *); \
    esp_err_t __wrap_ ## fn(ppa_client_handle_t client, const type *config) \
    { \
        in_driver = 1; \
        int64_t t = esp_timer_get_time(); \
        esp_err_t result = __real_ ## fn(client, config); \
        current[DRIVER] += esp_timer_get_time() - t; \
        in_driver = 0; \
        return result; \
    }
TIMER(ppa_do_fill, ppa_fill_oper_config_t)
TIMER(ppa_do_blend, ppa_blend_oper_config_t)
TIMER(ppa_do_scale_rotate_mirror, ppa_srm_oper_config_t)

typedef enum { GRAY, RGB, CLEAR, BLEND, FLIP, MIRROR, SLICE, STRIP, PARTIAL, GRAY_ROI } operation_t;
static const char *const names[] = {"fill.g", "fill.r", "clear.r", "blend", "flip", "mirror", "slice", "strip", "blend.roi", "fill.g.roi"};
static int compare_int(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static esp_vision_libs_status_t run(esp_vision_libs_context_t ctx, operation_t op,
                                    esp_vision_libs_image_view_t *src, esp_vision_libs_image_buffer_t *dst)
{
    const esp_vision_libs_draw_config_t style = {.fill = true, .color = {199, 47, 113}, .thickness = 1};
    const esp_vision_libs_rect_t area = {op == STRIP ? 7 : 0, 0, dst->width - (op == STRIP ? 26 : 0), dst->height};
    const esp_vision_libs_mask_config_t mask = {0};
    const esp_vision_libs_operand_t arg = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = src};
    esp_vision_libs_transform_config_t cfg = {
        .x_scale = 1, .y_scale = 1, .alpha = 255, .rgb_channel = -1,
        .mirror_y = op == FLIP, .mirror_x = op == MIRROR, .black_background = op != BLEND && op != PARTIAL,
    };
    if (op == GRAY_ROI) {
        const esp_vision_libs_rect_t roi = {16, 3, dst->width - 32, dst->height - 8};
        return esp_vision_libs_draw_rectangle(ctx, dst, &roi, &style);
    }
    if (op == PARTIAL) {
        const esp_vision_libs_rect_t roi = {8, 4, dst->width - 32, dst->height - 8};
        const esp_vision_libs_point_t position = {16, 3};
        return esp_vision_libs_draw_image(ctx, dst, &arg, position, &roi, &cfg);
    }
    if (op == BLEND) {
        return esp_vision_libs_draw_image(ctx, dst, &arg, (esp_vision_libs_point_t) {
            0, 0
        }, NULL, &cfg);
    }
    if (op == FLIP || op == MIRROR || op == SLICE) {
        return esp_vision_libs_image_transform(ctx, src, op == SLICE ? &area : NULL, &cfg, dst);
    }
    if (op == CLEAR) {
        return esp_vision_libs_draw_clear(ctx, dst, style.color, &mask);
    }
    return esp_vision_libs_draw_rectangle(ctx, dst, &area, &style);
}

static void profile(esp_vision_libs_context_t ctx, operation_t op, int width, int height, int cold, int offset)
{
    const int step = (op == GRAY || op == GRAY_ROI) ? 1 : 2;
    const int bytes = width * height * step;
    int sw = width + (op == SLICE ? 16 : 0);
    const int in_size = sw * height * step;
    uint8_t *source = buf[0] + LINE;
    uint8_t *target = buf[1] + LINE + offset;
    REQUIRE(in_size <= CAPACITY && bytes <= CAPACITY && !(bytes % LINE));
    const unsigned char suffix = 0xa7;
    memset(target - LINE, suffix, LINE);
    memset(target + bytes, suffix, LINE);
    const int fmt = step == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE;
    esp_vision_libs_image_view_t src = {source, in_size, sw, height, sw * step, fmt};
    esp_vision_libs_image_buffer_t dst = {target, bytes, width, height, width * step, fmt};
    static const int arms[] = {0, 3, 1};
    // 0 prevents acceleration, 3 restores the former PPA-first dispatch,
    // 1 runs the production selection. Re-prime identical addresses each time.
    const int count = sizeof(arms) / sizeof(arms[0]);
    unsigned kinds[4] = {0};
    for (int i = -3; i < N; ++i) {
        for (int k = 0; k < count; ++k) {
            const int mode = arms[(i + count + k) % count];
            if (op == BLEND || op == FLIP || op == MIRROR || op == SLICE || op == PARTIAL) {
                memcpy(source, buf[2], in_size);
            }
            memset(target, (uint8_t)(0xb0 + i), bytes);
            if (cold) {
                // 1 evicts the clean lines, 2 writes back without eviction.
                const int flags = ESP_CACHE_MSYNC_FLAG_DIR_C2M | (cold == 1 ? ESP_CACHE_MSYNC_FLAG_INVALIDATE : 0);
                ESP_ERROR_CHECK(esp_cache_msync(source, in_size, flags));
                ESP_ERROR_CHECK(esp_cache_msync(buf[1] + LINE, bytes + (offset ? LINE : 0), flags));
            }
            evtest_reset(mode);
            memset(current, 0, sizeof(current));
            tracing = 1;
            int64_t start = esp_timer_get_time();
            esp_vision_libs_status_t result = run(ctx, op, &src, &dst);
            current[TOTAL] = esp_timer_get_time() - start;
            tracing = 0;
            REQUIRE(result == ESP_VISION_LIBS_OK);
            current[DRIVER] -= current[WRITEBACK] + current[INVALIDATE];
            current[CALLS] = evtest_hits();
            unsigned mask = evtest_mask();
            REQUIRE(mode || !mask);
            REQUIRE((current[CALLS] > 0) == (mask != 0));
            if (mode == 3 && !offset) {
                REQUIRE(mask == 2);
            }
            if (mode == 1 && !offset && width == 320) {
                const bool fast_srm = CONFIG_SPIRAM_SPEED == 250 && (op == FLIP || op == SLICE);
                REQUIRE(mask == (op == MIRROR || fast_srm ? 2 : 1));
            }
            if (mode == 1 && width == 640 && step == 1) {
                const bool paired = height >= 560;
                REQUIRE(mask == (paired ? 2 : 1));
            }
            if (mode == 1 && !offset && width == 640 && step == 2) {
                REQUIRE(mask == 2);
            }
            if (mode == 1 && op == PARTIAL && width == 480) {
                REQUIRE(mask == 2);
            }
            if (offset) {
                REQUIRE(!(mask & 2));
            }
            if (i == -3) {
                kinds[mode] = mask;
            }
            REQUIRE(kinds[mode] == mask);
            unsigned sum = 0;
            start = esp_timer_get_time();
            for (int j = 0; j < bytes; j += LINE) {
                sum += target[j];
            }
            current[READ] = esp_timer_get_time() - start;
            sink = sum;
            if (op == BLEND || op == FLIP || op == MIRROR || op == SLICE || op == PARTIAL) {
                REQUIRE(!memcmp(source, buf[2], in_size));
            }
            if (!k) {
                memcpy(buf[3], target, bytes);
            } else {
                REQUIRE(!memcmp(buf[3], target, bytes));
            }
            for (int j = 0; j < LINE; j++) {
                REQUIRE(target[j - LINE] == suffix && target[bytes + j] == suffix);
            }
            if (i >= 0) {
                for (int f = 0; f < FIELDS; f++) {
                    samples[mode][f][i] = current[f];
                }
            }
        }
        if (i % 4 == 0) {
            vTaskDelay(1);
        }
    }
    for (int k = 0; k < count; ++k) {
        const int mode = arms[k];
        int med[FIELDS];
        for (int f = 0; f < FIELDS; ++f) {
            qsort(samples[mode][f], N, sizeof(int), compare_int);
            med[f] = samples[mode][f][(N - 1) / 2];
        }
        printf("COST op=%s w=%d h=%d cold=%d off=%d mode=%d mask=%u calls=%d p50=%d p95=%d wb=%d inv=%d post=%d engine=%d read=%d wbytes=%d ibytes=%d pbytes=%d exact=1 guard=1\n",
               names[op], width, height, cold, offset, mode, kinds[mode], med[CALLS], med[TOTAL],
               samples[mode][TOTAL][(95 * N - 1) / 100], med[WRITEBACK], med[INVALIDATE], med[POST],
               med[DRIVER], med[READ], med[WBYTES], med[IBYTES], med[PBYTES]);
    }
}

static void run_profile(esp_vision_libs_context_t ctx)
{
    for (unsigned j = 0; j < 4; ++j) {
        buf[j] = heap_caps_aligned_alloc(LINE, CAPACITY + LINE * 3, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        REQUIRE(buf[j]);
    }
    for (unsigned j = 0; j < CAPACITY; ++j) {
        buf[2][j] = (j * 77) ^ (j >> 7);
    }
    REQUIRE(CONFIG_CACHE_L2_CACHE_LINE_SIZE == LINE);
    printf("PROFILE line=%d mod128=%u n=%d\n", CONFIG_CACHE_L2_CACHE_LINE_SIZE, (unsigned)((uintptr_t)buf[1] % 128), N);
    for (int op = GRAY; op <= STRIP; ++op) {
        for (int cold = 0; cold <= 2; ++cold) {
            profile(ctx, op, 320, 240, cold, 0);
        }
        if (op != SLICE && op != STRIP && op != MIRROR) {
            profile(ctx, op, 320, 240, 0, 16);
            profile(ctx, op, 320, 240, 0, 2);
        }
    }
    for (int op = GRAY; op <= FLIP; ++op) {
        profile(ctx, op, 480, 480, 0, 0);
        profile(ctx, op, 640, 480, 0, 0);
    }
    profile(ctx, RGB, 384, 200, 0, 0);
    profile(ctx, BLEND, 384, 200, 0, 0);
    profile(ctx, GRAY, 384, 200, 0, 0);
    profile(ctx, RGB, 480, 320, 0, 0);
    profile(ctx, RGB, 512, 384, 0, 0);
    profile(ctx, GRAY, 640, 832, 0, 0);
    profile(ctx, SLICE, 480, 480, 0, 0);
    profile(ctx, STRIP, 480, 480, 0, 0);
    profile(ctx, GRAY, 640, 640, 0, 0);
    profile(ctx, GRAY, 640, 560, 0, 0);
    profile(ctx, GRAY, 640, 576, 0, 0);
    profile(ctx, GRAY_ROI, 640, 560, 0, 0);
    profile(ctx, GRAY_ROI, 640, 576, 0, 0);
    profile(ctx, GRAY_ROI, 640, 640, 0, 0);
    profile(ctx, PARTIAL, 320, 240, 0, 0);
    profile(ctx, PARTIAL, 480, 480, 0, 0);
    profile(ctx, PARTIAL, 640, 480, 0, 0);
    profile(ctx, BLEND, 328, 240, 0, 0);
    profile(ctx, FLIP, 336, 240, 0, 0);
    profile(ctx, SLICE, 344, 240, 0, 0);
    for (unsigned j = 0; j < 4; ++j) {
        free(buf[j]);
    }
    evtest_reset(1);
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(2200));
    const esp_vision_libs_context_config_t limits = {
        .workspace_psram_bytes = 2 * 1024 * 1024,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t ctx = NULL;
    REQUIRE(esp_vision_libs_context_create(&limits, &ctx) == ESP_VISION_LIBS_OK);
    run_profile(ctx);
    REQUIRE(esp_vision_libs_context_destroy(&ctx) == ESP_VISION_LIBS_OK);
    printf("ACCEL_PASS\n");
}
