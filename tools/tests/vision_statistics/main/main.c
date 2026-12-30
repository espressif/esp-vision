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

#define CHECK(x) do { if (!(x)) { printf("STAT_FAIL %d\n", __LINE__); abort(); } } while (0)
enum { W = 319, H = 240, N = W * H };
static unsigned count_us;
#ifdef STATISTICS_TRACE
unsigned regression_us, mapping_us;
#endif

void __real_evl_image_gray8_counts(const esp_vision_libs_image_view_t *, const esp_vision_libs_rect_t *,
                                   const esp_vision_libs_image_view_t *, uint32_t *);

void __wrap_evl_image_gray8_counts(const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi,
                                   const esp_vision_libs_image_view_t *diff, uint32_t *counts)
{
    unsigned start = esp_timer_get_time();
    __real_evl_image_gray8_counts(image, roi, diff, counts);
    count_us = (unsigned)esp_timer_get_time() - start;
}

static void measure(esp_vision_libs_context_t ctx, uint8_t *pixels, uint8_t *output, int pattern, int bins)
{
    const esp_vision_libs_image_view_t src = {pixels, N, W, H, W, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t dst = {output, N, W, H, W, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_histogram_config_t cfg = {.bin_count = {bins}};
    const esp_vision_libs_histeq_config_t eq = {0};
    const esp_vision_libs_threshold_t bright = {{192}, {255}};
    const esp_vision_libs_regression_config_t fit = {
        .thresholds = {&bright, 1, false}, .x_stride = 2, .y_stride = 1, .area_threshold = 10, .pixels_threshold = 10,
    };
    esp_vision_libs_regression_result_t line = {0};
    float hist[256] = {0};
    esp_vision_libs_histogram_buffer_t out = {.bins = {{hist, 256, 0, 0}}};
    esp_vision_libs_histogram_view_t view = {.channels = ESP_VISION_LIBS_CHANNEL_GRAY, .bin_count = {bins}, .bins = {hist}};
    esp_vision_libs_statistics_t stats = {0}, reduced = {0};
    const esp_vision_libs_rect_t empty = {0, 0, 0, H};
    CHECK(esp_vision_libs_image_histogram(ctx, &src, &empty, &cfg, &out) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    for (int j = 0; j < N; ++j) {
        pixels[j] = pattern == 0 ? 0 : pattern == 1 ? 255 : pattern == 2 ? (j & 1) * 255 : j & 255;
    }
    for (int i = -1; i < 5; ++i) {
        count_us = 0;
#ifdef STATISTICS_TRACE
        regression_us = mapping_us = 0;
#endif
        unsigned a = esp_timer_get_time();
        CHECK(!esp_vision_libs_image_histogram(ctx, &src, NULL, &cfg, &out));
        unsigned b = esp_timer_get_time(), count = count_us;
        CHECK(!esp_vision_libs_histogram_statistics(&view, &reduced));
        unsigned c = esp_timer_get_time();
        CHECK(!esp_vision_libs_image_statistics(ctx, &src, NULL, &cfg, &stats));
        unsigned d = esp_timer_get_time();
        CHECK(!esp_vision_libs_image_regression(ctx, &src, NULL, &fit, &line));
        unsigned e = esp_timer_get_time();
        count_us = 0;
        CHECK(!esp_vision_libs_image_histeq(ctx, &src, NULL, &eq, &dst));
        unsigned f = esp_timer_get_time();
        CHECK(out.bins[0].count == bins && count && count_us);
        CHECK(!memcmp(&stats.values[0], &reduced.values[0], sizeof(reduced.values[0])));
        float sum = 0;
        for (int k = 0; k < bins; ++k) {
            sum += hist[k];
        }
        CHECK(sum > 0.9999f && sum < 1.0001f);
#ifdef STATISTICS_TRACE
        CHECK(regression_us && regression_us <= e - d && mapping_us && mapping_us <= f - e - count_us);
        printf("SCAN %d %d %d %u %u\n", pattern, bins, i, regression_us, mapping_us);
#endif
        printf("STAT %d %d %d %u %u %u %u %u %u %u %08x %08x %d %d\n",
               pattern, bins, i, b - a, count, c - b, d - c, e - d, f - e, count_us,
               (unsigned)esp_rom_crc32_le(0, pixels, N), (unsigned)esp_rom_crc32_le(0, output, N),
               (int)stats.values[0].mean, (int)line.valid);
    }
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(1600));
    const esp_vision_libs_context_config_t cfg = {
        .workspace_internal_bytes = 8192, .workspace_psram_bytes = 262144,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t ctx = NULL;
    CHECK(!esp_vision_libs_context_create(&cfg, &ctx));
    uint8_t *data = heap_caps_malloc(2 * (N + 1), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    CHECK(data);
    for (int pattern = 0; pattern < 4; ++pattern) {
        for (int i = 0; i < 2; ++i) {
            measure(ctx, data + 1, data + N + 2, pattern, i ? 17 : 256);
        }
    }
    heap_caps_free(data);
    CHECK(!esp_vision_libs_context_destroy(&ctx));
    printf("STAT_PASS\n");
}
