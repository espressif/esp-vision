/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
// Single-option comparison for RGB565 vertical flip and full opaque draw.
#include "esp_vision_libs.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if CONFIG_ESP_VISION_LIBS_PPA_SRM || CONFIG_ESP_VISION_LIBS_PPA_BLEND
#error "Disable PPA SRM and BLEND to isolate the RGB565 PIE row copy"
#endif

#define CHECK(test) do { if (!(test)) { printf("ACCEL_FAIL line=%d %s\n", __LINE__, #test); abort(); } } while (0)
enum { W = 320, H = 240, SIZE = W * H * 2, LINE = 128, N = 120, WARM = 3 };
static uint8_t *buf[6];
#if CONFIG_ESP_VISION_LIBS_RGB565_PIE
#define ARM "B"
#else
#define ARM "A"
#endif

#if VISION_P4_ROWCOPY_TRACE
static int calls;
void __real_evl_pie_copy_row(const uint8_t *src, uint8_t *dst, size_t bytes);
void __wrap_evl_pie_copy_row(const uint8_t *src, uint8_t *dst, size_t bytes)
{
    __real_evl_pie_copy_row(src, dst, bytes);
    ++calls;
}
#endif

static int compare(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static void run(esp_vision_libs_context_t ctx, bool draw, int mode, int offset, int dst_offset)
{
    uint8_t *left = buf[2] + LINE + offset;
    uint8_t *right = buf[3] + LINE + offset;
    uint8_t *out = buf[4] + LINE + dst_offset;
    uint8_t *input = draw ? right : left;
    const esp_vision_libs_image_view_t src = {input, SIZE, W, H, W * 2, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_image_buffer_t dst = {out, SIZE, W, H, W * 2, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &src};
    const esp_vision_libs_transform_config_t cfg = {
        .x_scale = 1, .y_scale = 1, .rgb_channel = -1, .alpha = 255, .black_background = !draw, .mirror_y = !draw,
    };
    const esp_vision_libs_point_t pos = {0, 0};
    for (int y = 0; y < H; y++) {
        const int sy = draw ? y : H - 1 - y;
        memcpy(buf[5] + y * W * 2, buf[draw] + sy * W * 2, W * 2);
    }
    uint32_t hash = 2166136261U;
    for (int i = 0; i < SIZE; i++) {
        hash = (hash ^ buf[5][i]) * 16777619U;
    }
    for (int i = 2; i < 5; i++) {
        memset(buf[i] + (i == 4 ? dst_offset : offset), 0xa7, LINE);
        memset(buf[i] + LINE + (i == 4 ? dst_offset : offset) + SIZE, 0xa7, LINE);
    }
    int cold = 0, times[N], hits = -1;
#if VISION_P4_ROWCOPY_TRACE
    calls = 0;
#endif
    for (int i = -WARM; i < N; i++) {
        // 0 follows operators.c including both input writes, 1 prepares
        // only the active input and output, 2 reuses the same live pair.
        if (!mode || i == -WARM) {
            memcpy(left, buf[0], SIZE);
            memcpy(right, buf[1], SIZE);
        } else if (mode == 1) {
            memcpy(input, buf[draw], SIZE);
        }
        if (mode != 2 || i == -WARM) {
            memcpy(out, buf[0], SIZE);
        } else {
            out[(i + WARM) * 757 % SIZE] ^= 255;
        }
        int64_t start = esp_timer_get_time();
        int status = draw ? esp_vision_libs_draw_image(ctx, &dst, &operand, pos, NULL, &cfg) :
                     esp_vision_libs_image_transform(ctx, &src, NULL, &cfg, &dst);
        int us = esp_timer_get_time() - start;
        CHECK(!status);
        if (i == -WARM) {
            cold = us;
        }
        if (i >= 0) {
            times[i] = us;
        }
        if (mode == 2 && i < N - 1) {
            CHECK(out[(i + WARM) * 757 % SIZE] == buf[5][(i + WARM) * 757 % SIZE]);
        } else {
            CHECK(!memcmp(buf[0], left, SIZE) && !memcmp(buf[1], right, SIZE) && !memcmp(buf[5], out, SIZE));
        }
        for (int j = 0; j < LINE; j++) {
            for (int k = 2; k < 5; k++) {
                const int index = (k == 4 ? dst_offset : offset) + j;
                CHECK(buf[k][index] == 0xa7 && buf[k][index + LINE + SIZE] == 0xa7);
            }
        }
        if (!(i % 16)) {
            vTaskDelay(1);
        }
    }
#if VISION_P4_ROWCOPY_TRACE
    hits = calls;
    CHECK(hits == (dst_offset || (offset & 1) ? 0 : H * (N + WARM)));
#endif
    qsort(times, N, sizeof(int), compare);
    printf("COPY name=%s arm=%s mode=%d offset=%d dst_offset=%d hash=%08x n=%d warmup=%d cold=%d p50=%d p95=%d hits=%d guard=1 exact=1\n",
           draw ? "blend.rgb" : "srm.rgb.2", ARM, mode, offset, dst_offset, (unsigned)hash, N, WARM, cold,
           times[(N - 1) / 2], times[(95 * N - 1) / 100], hits);
}

// Exercise all shifts, the minimum row size and each remainder of the three-vector loop.
static void verify_spans(esp_vision_libs_context_t ctx)
{
    const esp_vision_libs_transform_config_t cfg = {.x_scale = 1, .y_scale = 1, .rgb_channel = -1, .alpha = 255};
    const esp_vision_libs_point_t origin = {0};
    const unsigned widths[] = {56, 63, 64, 65, 72, 80, 88, 96, 104, 112, 120, 320};
    unsigned cases = 0;
    for (unsigned i = 0; i < sizeof(widths) / sizeof(widths[0]); ++i) {
        const size_t bytes = widths[i] * 2;
        for (unsigned off = 0; off < 16; ++off) {
            for (unsigned layout = 0; layout < 4; ++layout) {
                const size_t pitch = 672 + (layout == 2 ? 2 : 0);
                const size_t stride = 672 + (layout == 3 ? 2 : 0);
                uint8_t *src = buf[2] + LINE + off;
                uint8_t *out = buf[3] + LINE + (layout == 1 ? 2 : 0);
                const esp_vision_libs_image_view_t view = {
                    src, pitch + bytes, widths[i], 2, pitch, ESP_VISION_LIBS_RGB565_LE
                };
                const esp_vision_libs_operand_t input = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &view};
                esp_vision_libs_image_buffer_t dst = {
                    out, stride + bytes, widths[i], 2, stride, ESP_VISION_LIBS_RGB565_LE
                };
                memcpy(buf[2], buf[0], 1536);
                memset(buf[3], 0xa7, 1536);
                memset(buf[4], 0xa7, 1536);
                memcpy(buf[4] + (out - buf[3]), src, bytes);
                memcpy(buf[4] + (out - buf[3]) + stride, src + pitch, bytes);
#if VISION_P4_ROWCOPY_TRACE
                calls = 0;
#endif
                CHECK(!esp_vision_libs_draw_image(ctx, &dst, &input, origin, NULL, &cfg));
                CHECK(!memcmp(buf[0], buf[2], 1536) && !memcmp(buf[3], buf[4], 1536));
#if VISION_P4_ROWCOPY_TRACE
                CHECK(calls == (!layout && !(off & 1) && bytes >= 128 && !(bytes & 15) ? 2 : 0));
#endif
                ++cases;
            }
        }
    }
    printf("COPY_SPANS cases=%u guard=1 exact=1\n", cases);
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(1800));
    printf("RESOURCE_BEGIN arm=%s speed=%d\n", ARM, CONFIG_SPIRAM_SPEED);
    const esp_vision_libs_context_config_t config = {
        .workspace_psram_bytes = 65536, .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t ctx = NULL;
    CHECK(!esp_vision_libs_context_create(&config, &ctx));
    for (int i = 0; i < 6; i++) {
        buf[i] = heap_caps_aligned_alloc(LINE, SIZE + 3 * LINE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        CHECK(buf[i]);
    }
    uint32_t seed = 0x87545131;
    for (int j = 0; j < 2; j++) {
        for (int i = 0; i < SIZE; i++) {
            seed = seed * 1664525U + 1013904223U;
            buf[j][i] = seed >> 24;
        }
    }
    verify_spans(ctx);
    for (int draw = 0; draw <= 1; draw++) {
        for (int mode = 0; mode < 3; mode++) {
            run(ctx, draw, mode, 0, 0);
            run(ctx, draw, mode, 2, 0);
        }
        run(ctx, draw, 0, 4, 4);
    }
    CHECK(!esp_vision_libs_context_destroy(&ctx));
    for (int i = 0; i < 6; i++) {
        free(buf[i]);
    }
    CHECK(heap_caps_check_integrity_all(true));
    printf("ACCEL_PASS\n");
}
