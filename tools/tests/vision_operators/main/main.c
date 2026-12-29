/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_vision_libs.h"
#include "esp_heap_caps.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("OP_FAIL %d\n", __LINE__); abort(); } } while (0)
enum { W = 159, H = 120, N = W * H, RUNS = 5 };
#ifdef OP_TRACE
unsigned op_us[3];
#endif

static void filters(esp_vision_libs_context_t ctx, uint8_t *mem)
{
    const int32_t kernel[] = {-1, 0, 1, -2, 0, 2, -1, 0, 1};
    const esp_vision_libs_convolve_config_t conv = {
        .common.radius = 1, .kernel = kernel, .kernel_count = 9, .multiplier = 1,
    };
    const esp_vision_libs_gaussian_config_t gaussian = {.common.radius = 1, .multiplier = 0.0625f};
    const esp_vision_libs_morphology_config_t morph = {.radius = 1, .threshold = 8};
    for (int bpp = 1; bpp <= 2; ++bpp) {
        const size_t size = N * bpp;
        esp_vision_libs_image_buffer_t dst = {mem, size, W, H, W * bpp, bpp == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE};
        const esp_vision_libs_image_view_t src = {mem, size, W, H, W * bpp, dst.format};
        for (int j = 0; j < (bpp == 1 ? 10 : 4); ++j) {
            const esp_vision_libs_filter_config_t mean = {.radius = 1};
            const esp_vision_libs_edges_config_t edge = {
                .method = ESP_VISION_LIBS_EDGE_CANNY, .low_threshold = j == 6 ? 0 : j == 7 ? 255 : 100,
                .high_threshold = j == 6 ? 0 : j == 7 ? 255 : 200,
            };
            for (int i = -1; i < RUNS; ++i) {
                for (unsigned k = 0; k < size; ++k) {
                    mem[k] = j == 5 ? 0 : j == 8 ? (k % W < 80 ? 255 : 0) :
                             j == 9 ? (k * 73 + (k >> 3) * 11) & 255 : k & 255;
                }
                unsigned start = esp_timer_get_time();
                if (j == 0) {
                    CHECK(!esp_vision_libs_image_mean(ctx, &src, NULL, &mean, &dst));
                } else if (j == 1) {
                    CHECK(!esp_vision_libs_image_convolve(ctx, &src, NULL, &conv, &dst));
                } else if (j == 2) {
                    CHECK(!esp_vision_libs_image_gaussian(ctx, &src, NULL, &gaussian, &dst));
                } else if (j == 3) {
                    CHECK(!esp_vision_libs_image_erode(ctx, &src, NULL, &morph, &dst));
                } else {
                    CHECK(!esp_vision_libs_image_edges(ctx, &src, NULL, &edge, &dst));
                }
                unsigned elapsed = (unsigned)esp_timer_get_time() - start;
                printf("FILTER %d %d %d %u %08x\n", bpp, j, i, elapsed, (unsigned)esp_rom_crc32_le(0, mem, size));
#ifdef OP_TRACE
                if (j >= 4) {
                    printf("CANNY %d %d %u %u %u\n", j, i, op_us[0], op_us[1], op_us[2]);
                }
#endif
            }
        }
    }
}

static void drawing(esp_vision_libs_context_t ctx, uint8_t *mem)
{
    enum { WIDTH = 127, HEIGHT = 55, PIXELS = WIDTH * HEIGHT };
    const esp_vision_libs_color_t black = {0, 0, 0};
    const esp_vision_libs_draw_config_t style = {.color = black, .thickness = 1};
    const esp_vision_libs_circle_geometry_t circle = {60, 26, 23};
    uint8_t *mask = mem + PIXELS * 2;
    const esp_vision_libs_image_view_t view = {mask, PIXELS, WIDTH, HEIGHT, WIDTH, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_mask_config_t selected = {&view};
    for (int bpp = 1; bpp <= 2; ++bpp) {
        const size_t size = PIXELS * bpp;
        esp_vision_libs_image_buffer_t dst = {mem, size, WIDTH, HEIGHT, WIDTH * bpp, bpp == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE};
        for (int j = 0; j < 10; ++j) {
            const esp_vision_libs_segment_t segment = {{125, 30}, {j == 1 ? 125 : 0, j == 0 ? 30 : 1}};
            esp_vision_libs_draw_config_t cfg = style;
            cfg.fill = j == 4;
            for (int k = 0; k < PIXELS; ++k) {
                mask[k] = j == 5 ? 127 : j == 6 ? 128 : j == 7 ? (k & 1) * 255 :
                          j == 8 ? ((k / 48) & 1) * 255 : (k * 73 + k / 7) & 255;
            }
            for (int i = -1; i < RUNS; ++i) {
                memset(mem, 255, size);
                unsigned start = esp_timer_get_time();
                if (j < 3) {
                    CHECK(!esp_vision_libs_draw_line(ctx, &dst, &segment, &cfg));
                } else if (j < 5) {
                    CHECK(!esp_vision_libs_draw_circle(ctx, &dst, &circle, &cfg));
                } else {
                    CHECK(!esp_vision_libs_draw_clear(ctx, &dst, black, &selected));
                }
                const unsigned elapsed = (unsigned)esp_timer_get_time() - start;
                if (j >= 5) {
                    for (int k = 0; k < PIXELS * bpp; ++k) {
                        CHECK(mem[k] == (mask[k / bpp] >= 128 ? 0 : 255));
                    }
                }
                printf("DRAW %d %d %d %u %08x\n", bpp, j, i, elapsed, (unsigned)esp_rom_crc32_le(0, mem, size));
            }
        }
    }
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(1500));
    const esp_vision_libs_context_config_t cfg = {
        .workspace_psram_bytes = 2 * 1024 * 1024, .persistent_internal_limit = SIZE_MAX,
        .persistent_psram_limit = SIZE_MAX, .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t ctx = NULL;
    CHECK(!esp_vision_libs_context_create(&cfg, &ctx));
    uint8_t *mem = heap_caps_aligned_alloc(128, 2 * N, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    CHECK(mem);
    filters(ctx, mem);
    drawing(ctx, mem);
    heap_caps_free(mem);
    CHECK(!esp_vision_libs_context_destroy(&ctx));
    puts("OP_PASS");
}
