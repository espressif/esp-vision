/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vision_libs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

void evtest_reset(int enable);
unsigned evtest_hits(void);
unsigned evtest_mask(void);

enum { W = 64, H = 64, AREA = W * H, GUARD = 32, N = 30, WARM = 3 };

static int compare(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static bool measure(unsigned op, uint8_t *data)
{
    static const char *names[] = {"draw_clear", "image_decode", "match_template"};
    static const char header[] = "P5\n64 64\n255\n";
    uint8_t *pixels = data + GUARD;
    uint8_t *expected = data + AREA + 2 * GUARD;
    uint8_t *source = expected + AREA + GUARD;
    uint8_t *encoded = source - (sizeof(header) - 1);
    memcpy(encoded, header, sizeof(header) - 1);
    unsigned seed = 347;
    for (int i = 0; i < AREA; ++i) {
        seed = seed * 1664525U + 1013904223U;
        source[i] = seed >> 24;
        expected[i] = op == 0 ? 255 : op == 1 ? source[i] : 0xa7;
    }
    uint8_t patch[64];
    for (int i = 0; i < 8; ++i) {
        memcpy(patch + 8 * i, source + (i + 8) * W + 8, 8);
    }
    const esp_vision_libs_context_config_t limits = {
        .workspace_psram_bytes = 128 * 1024,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t ctx = NULL;
    if (esp_vision_libs_context_create(&limits, &ctx)) {
        return false;
    }
    const esp_vision_libs_image_view_t src = {source, AREA, W, H, W, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t pattern = {patch, 64, 8, 8, 8, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t dst = {pixels, AREA, W, H, W, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_mask_config_t mask = {NULL};
    const esp_vision_libs_color_t white = {255, 255, 255};
    const esp_vision_libs_bytes_view_t bytes = {encoded, sizeof(header) - 1 + AREA};
    const esp_vision_libs_decode_config_t decode = {.codec = ESP_VISION_LIBS_CODEC_PNM};
    const esp_vision_libs_template_config_t config = {ESP_VISION_LIBS_SEARCH_EX, 0.95f, 2};
    int us[2][N] = {0}, status = 0;
    bool exact = true, guard = true;
    unsigned hits[2] = {0}, masks[2] = {0};
    float correlation = 0;
    for (int i = -WARM; i < N; ++i) {
        for (int j = 0; j < 2; ++j) {
            int arm = (i + WARM + j) % 2;
            memset(data, 0xa7, AREA + 2 * GUARD);
            esp_vision_libs_template_result_t result = {0};
            evtest_reset(arm);
            int64_t start = esp_timer_get_time();
            if (op == 0) {
                status |= esp_vision_libs_draw_clear(ctx, &dst, white, &mask);
            } else if (op == 1) {
                status |= esp_vision_libs_image_decode(ctx, bytes, &decode, &dst);
            } else {
                status |= esp_vision_libs_match_template(ctx, &src, &pattern, NULL, &config, &result);
            }
            int elapsed = (int)(esp_timer_get_time() - start);
            if (i >= 0) {
                us[arm][i] = elapsed;
            }
            hits[arm] += evtest_hits();
            masks[arm] |= evtest_mask();
            if (op == 2) {
                if (i == -WARM && !j) {
                    correlation = result.correlation;
                }
                exact &= result.valid && result.box.x == 8 && result.box.y == 8 &&
                         result.box.width == 8 && result.box.height == 8 &&
                         result.correlation == correlation && correlation >= 0.99f;
            }
            exact &= !memcmp(pixels, expected, AREA);
            for (unsigned k = 0; k < GUARD; ++k) {
                guard &= data[k] == 0xa7 && pixels[AREA + k] == 0xa7;
            }
            seed = 347;
            for (unsigned k = 0; k < AREA; ++k) {
                seed = seed * 1664525U + 1013904223U;
                guard &= source[k] == (seed >> 24);
            }
            guard &= !memcmp(encoded, header, sizeof(header) - 1);
            for (int k = 0; k < 8; ++k) {
                guard &= !memcmp(patch + 8 * k, source + (k + 8) * W + 8, 8);
            }
        }
        vTaskDelay(1);
    }
    for (int arm = 0; arm < 2; ++arm) {
        qsort(us[arm], N, sizeof(int), compare);
    }
    const bool dispatch = !(hits[0] | hits[1] | masks[0] | masks[1]);
    esp_vision_libs_memory_info_t memory = {0};
    status |= esp_vision_libs_context_get_memory_info(ctx, &memory);
    status |= esp_vision_libs_context_destroy(&ctx);
    printf("S3_EXTRA name=%s w=%d h=%d n=%d a50=%d a95=%d b50=%d b95=%d ahit=%u bhit=%u amask=%u bmask=%u "
           "exact=%d guard=%d dispatch=%d status=%d oracle=%d wi=%zu wp=%zu\n", names[op], W, H, N, us[0][14],
           us[0][28], us[1][14], us[1][28], hits[0], hits[1], masks[0], masks[1], exact, guard, dispatch,
           status, exact, memory.workspace_internal_high_water, memory.workspace_psram_high_water);
    return !status && exact && guard && dispatch;
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(5000));
    printf("S3_AB_START mode=DE core=%d mhz=%u psram=%u elf=", xPortGetCoreID(),
           CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, CONFIG_SPIRAM_SPEED);
    const esp_app_desc_t *desc = esp_app_get_description();
    for (unsigned i = 0; i < sizeof(desc->app_elf_sha256); ++i) {
        printf("%02x", desc->app_elf_sha256[i]);
    }
    puts("");
    uint8_t *data = heap_caps_aligned_alloc(64, 3 * AREA + 3 * GUARD, MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM);
    unsigned failed = !data;
    for (unsigned op = 0; data && op < 3; ++op) {
        failed += !measure(op, data);
    }
    free(data);
    failed += !heap_caps_check_integrity_all(true);
    puts(failed ? "S3_AB_FAIL" : "S3_AB_PASS");
    fflush(stdout);
}
