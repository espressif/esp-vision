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

enum { W = 160, H = 48, AREA = W * H, PAD = 64, N = 300, WARM = 3 };
static unsigned hits;

#ifdef CONFIG_ESP_VISION_LIBS_S3_PIXEL_PIE
#define MODE "GB"
void __real_evl_s3_gray_rgb565_blocks(const uint8_t *src, uint8_t *dst, uint32_t n);
void __wrap_evl_s3_gray_rgb565_blocks(const uint8_t *src, uint8_t *dst, uint32_t n)
{
    __real_evl_s3_gray_rgb565_blocks(src, dst, n);
    ++hits;
}
#else
#define MODE "GA"
#endif

static int compare(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static bool measure(unsigned op, esp_vision_libs_context_t ctx, uint8_t *base)
{
    static const char *names[] = {"convert", "resize", "transform"};
    uint8_t *input = base + PAD + 2;
    uint8_t *output = base + AREA + 4 * PAD;
    uint8_t *reference = base + 3 * AREA + 5 * PAD;
    const esp_vision_libs_image_view_t src = {input, AREA, W, H, W, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t dst = {output, AREA * 2, W, H, W * 2, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_resize_config_t resize = {ESP_VISION_LIBS_NEAREST};
    const esp_vision_libs_transform_config_t transform = {
        .x_scale = 1, .y_scale = 1, .black_background = true, .rgb_channel = -1, .alpha = 255,
    };
    memset(base, 0xa7, 3 * AREA + 5 * PAD);
    for (unsigned i = 0; i < AREA; ++i) {
        uint8_t gray = (uint8_t)(37 * i + 53);
        input[i] = gray;
        uint16_t rgb = ((gray >> 3) << 11) | ((gray >> 2) << 5) | (gray >> 3);
        reference[2 * i] = (uint8_t)rgb;
        reference[2 * i + 1] = (uint8_t)(rgb >> 8);
    }
    bool guard = true, exact = true;
    int times[N], status = 0;
    hits = 0;
    for (int i = -WARM; i < N; ++i) {
        memset(output, 0x59, 2 * AREA);
        int64_t start = esp_timer_get_time();
        if (!op) {
            status |= esp_vision_libs_image_convert(ctx, &src, NULL, &dst);
        } else if (op == 1) {
            status |= esp_vision_libs_image_resize(ctx, &src, NULL, &resize, &dst);
        } else {
            status |= esp_vision_libs_image_transform(ctx, &src, NULL, &transform, &dst);
        }
        int elapsed = (int)(esp_timer_get_time() - start);
        if (i >= 0) {
            times[i] = elapsed;
        }
        exact &= !memcmp(reference, output, 2 * AREA);
        for (unsigned k = 0; k < AREA; ++k) {
            guard &= input[k] == (uint8_t)(37 * k + 53);
        }
        for (unsigned k = 0; k < PAD; ++k) {
            guard &= (input - PAD)[k] == 0xa7 && input[AREA + k] == 0xa7 &&
                     (output - PAD)[k] == 0xa7 && output[2 * AREA + k] == 0xa7;
        }
        if (!(i % 16)) {
            vTaskDelay(2);
        }
    }
    uint32_t hash = 2166136261U;
    for (unsigned i = 0; i < 2 * AREA; ++i) {
        hash = (hash ^ output[i]) * 16777619U;
    }
    qsort(times, N, sizeof(int), compare);
    printf("S3_GRAY name=%s w=%d h=%d src=%08x dst=%08x n=%d p50=%d p95=%d hash=%08x hits=%u "
           "status=%d exact=%d guard=%d stack_free=%u\n",
           names[op], W, H, (unsigned)(uintptr_t)input, (unsigned)(uintptr_t)output, N, times[149], times[284],
           (unsigned)hash, hits, status, exact, guard, (unsigned)uxTaskGetStackHighWaterMark(NULL));
    return !status && !hits && exact && guard;
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(5000));
    printf("S3_AB_START mode=%s core=%d mhz=%u psram=%u elf=", MODE, xPortGetCoreID(),
           CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, CONFIG_SPIRAM_SPEED);
    const esp_app_desc_t *desc = esp_app_get_description();
    for (unsigned i = 0; i < sizeof(desc->app_elf_sha256); ++i) {
        printf("%02x", desc->app_elf_sha256[i]);
    }
    puts("");
    uint8_t *data = heap_caps_aligned_alloc(PAD, 5 * AREA + 5 * PAD, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    const esp_vision_libs_context_config_t config = {
        .workspace_psram_bytes = 128 * 1024,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t ctx = NULL;
    unsigned failed = !data || esp_vision_libs_context_create(&config, &ctx);
    if (!failed) {
        for (unsigned op = 0; op < 3; ++op) {
            failed += !measure(op, ctx, data);
        }
        failed += esp_vision_libs_context_destroy(&ctx) != ESP_VISION_LIBS_OK;
    }
    free(data);
    failed += !heap_caps_check_integrity_all(true);
    puts(failed ? "S3_AB_FAIL" : "S3_AB_PASS");
    fflush(stdout);
}
