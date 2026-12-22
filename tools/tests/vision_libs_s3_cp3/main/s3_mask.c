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

#ifdef VISION_S3_TRACE
void evtest_reset(int enable);
unsigned evtest_hits(void);
unsigned evtest_mask(void);
unsigned evtest_blocks(void);
#define MODE "DM"
#define ARMS 2
#else
#define MODE "MA"
#define ARMS 1
#endif

enum { W = 160, H = 48, AREA = W * H, PAD = 64, N = 30, WARM = 3 };
enum operation { MEDIAN, ERODE, DILATE, OPEN, CLOSE, TOP_HAT, BLACK_HAT };
static const char *const names[] = {"median", "erode", "dilate", "open", "close", "top_hat", "black_hat"};

static uint8_t selected(unsigned x, unsigned span, unsigned shift)
{
    return ((x + 2 * span - shift) / span) % 2 ? 255 : 0;
}

static int compare(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

// The GRAY8 API uses the fourth sorted value, quantized to six bits.
static void reference(enum operation op, const uint8_t *src, const uint8_t *mask, uint8_t *dst)
{
    for (int i = 0; i < AREA; ++i) {
        if (!mask[i]) {
            dst[i] = src[i];
            continue;
        }
        unsigned n = 0, count = 0;
        uint8_t window[9];
        for (int y = i / W - 1; y <= i / W + 1; ++y) {
            int row = y < 0 ? 0 : y < H ? y : H - 1;
            for (int x = i % W - 1; x <= i % W + 1; ++x) {
                int col = x < 0 ? 0 : x < W ? x : W - 1;
                uint8_t pixel = src[row * W + col];
                count += pixel != 0;
                if (op == MEDIAN) {
                    unsigned j = n++;
                    while (j && window[j - 1] > pixel) {
                        window[j] = window[j - 1];
                        --j;
                    }
                    window[j] = pixel;
                }
            }
        }
        if (op == MEDIAN) {
            dst[i] = window[3] & 0xfc;
        } else if (op == ERODE) {
            dst[i] = count < 5 ? 0 : src[i];
        } else {
            dst[i] = count > 4 ? 255 : src[i];
        }
    }
}

static esp_vision_libs_status_t execute(enum operation op, esp_vision_libs_context_t ctx,
                                        esp_vision_libs_image_view_t *src, esp_vision_libs_image_view_t *mask,
                                        esp_vision_libs_image_buffer_t *dst)
{
    const esp_vision_libs_median_config_t median = {.common = {.radius = 1, .mask = mask}, .percentile = 0.5f};
    const esp_vision_libs_morphology_config_t morph = {.radius = 1, .threshold = 4, .mask = mask};
    switch (op) {
    case MEDIAN:
        return esp_vision_libs_image_median(ctx, src, NULL, &median, dst);
    case ERODE:
        return esp_vision_libs_image_erode(ctx, src, NULL, &morph, dst);
    case DILATE:
        return esp_vision_libs_image_dilate(ctx, src, NULL, &morph, dst);
    case OPEN:
        return esp_vision_libs_image_open(ctx, src, NULL, &morph, dst);
    case CLOSE:
        return esp_vision_libs_image_close(ctx, src, NULL, &morph, dst);
    case TOP_HAT:
        return esp_vision_libs_image_top_hat(ctx, src, NULL, &morph, dst);
    case BLACK_HAT:
        return esp_vision_libs_image_black_hat(ctx, src, NULL, &morph, dst);
    }
    return ESP_VISION_LIBS_INVALID_ARGUMENT;
}

static bool measure(enum operation op, unsigned span, unsigned shift, uint8_t **data)
{
    uint8_t *expected = data[0], *tmp = data[1], *pixels = data[2] + PAD, *bits = data[3] + PAD;
    uint8_t *seed = data[4], *pattern = data[5];
    memset(data[2], 0xa7, AREA + 2 * PAD);
    memset(data[3], 0xa7, AREA + 2 * PAD);
    for (int i = 0; i < AREA; ++i) {
        seed[i] = (uint8_t)(37 * i + 53);
        pattern[i] = selected(i % W, span, shift);
    }
    memcpy(bits, pattern, AREA);
    if (op < OPEN) {
        reference(op, seed, bits, expected);
    } else {
        bool opening = op == OPEN || op == TOP_HAT;
        reference(opening ? ERODE : DILATE, seed, bits, tmp);
        reference(opening ? DILATE : ERODE, tmp, bits, expected);
        if (op >= TOP_HAT) {
            for (int i = 0; i < AREA; ++i) {
                expected[i] = bits[i] ? abs((int)expected[i] - seed[i]) : seed[i];
            }
        }
    }
    uint32_t hash = 2166136261U;
    for (unsigned i = 0; i < AREA; ++i) {
        hash = (hash ^ expected[i]) * 16777619U;
    }
    esp_vision_libs_image_view_t src = {pixels, AREA, W, H, W, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_view_t mask = {bits, AREA, W, H, W, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t dst = {pixels, AREA, W, H, W, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_context_config_t config = {
        .workspace_psram_bytes = 128 * 1024,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t ctx = NULL;
    if (esp_vision_libs_context_create(&config, &ctx)) {
        return false;
    }
    int times[ARMS][N], status = 0;
    unsigned hits[ARMS] = {0}, masks[ARMS] = {0}, blocks[ARMS] = {0};
    bool exact = true, guard = true, dispatch = true;
#ifdef VISION_S3_TRACE
    const unsigned rows = H * (op < OPEN ? 1 : 2);
    const unsigned calls = shift || span < 16 ? 0 : rows * (span == 16 ? 4 : span == 32 ? 2 : 1);
    const unsigned kernels = op == MEDIAN ? 1U << 17 : op == ERODE ? 1U << 15 : op == DILATE ? 1U << 16 : 3U << 15;
#endif
    for (int i = -WARM; i < N; ++i) {
        for (int j = 0; j < ARMS; ++j) {
            unsigned arm = (i + WARM + j) % ARMS;
            memcpy(pixels, seed, AREA);
#ifdef VISION_S3_TRACE
            evtest_reset(arm);
#endif
            int64_t start = esp_timer_get_time();
            status |= execute(op, ctx, &src, &mask, &dst);
            int elapsed = (int)(esp_timer_get_time() - start);
#ifdef VISION_S3_TRACE
            dispatch &= evtest_hits() == (arm ? calls : 0) &&
                        evtest_blocks() == (arm && calls ? rows * 4 : 0) &&
                        evtest_mask() == (arm && calls ? kernels : 0);
            if (i >= 0) {
                hits[arm] += evtest_hits();
                masks[arm] |= evtest_mask();
                blocks[arm] += evtest_blocks();
            }
#endif
            if (i >= 0) {
                times[arm][i] = elapsed;
            }
            exact &= !memcmp(pixels, expected, AREA);
            guard &= !memcmp(bits, pattern, AREA);
            for (unsigned k = 0; k < PAD; ++k) {
                guard &= data[2][k] == 0xa7 && data[3][k] == 0xa7 &&
                         pixels[AREA + k] == 0xa7 && bits[AREA + k] == 0xa7;
            }
        }
        if (!(i % 4)) {
            vTaskDelay(2);
        }
    }
    esp_vision_libs_memory_info_t mem = {0};
    status |= esp_vision_libs_context_get_memory_info(ctx, &mem);
    status |= esp_vision_libs_context_destroy(&ctx);
    for (int arm = 0; arm < ARMS; ++arm) {
        qsort(times[arm], N, sizeof(int), compare);
        printf("S3_MASK name=%s w=%d h=%d span=%u shift=%u arm=%d n=%d p50=%d p95=%d "
               "hash=%08x hits=%u mask=%u blocks=%u exact=%d guard=%d dispatch=%d status=%d wi=%zu wp=%zu stack_free=%u\n",
               names[op], W, H, span, shift, arm, N, times[arm][14], times[arm][28], (unsigned)hash,
               hits[arm], masks[arm], blocks[arm], exact, guard, dispatch, status,
               mem.workspace_internal_high_water, mem.workspace_psram_high_water,
               (unsigned)uxTaskGetStackHighWaterMark(NULL));
    }
    return !status && exact && guard && dispatch;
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
    uint8_t *data[6] = {0};
    unsigned failed = 0;
    for (unsigned i = 0; i < 6; ++i) {
        data[i] = heap_caps_aligned_alloc(PAD, AREA + 2 * PAD, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        failed += !data[i];
    }
    if (!failed) {
        static const unsigned spans[] = {1, 8, 15, 16, 32, 80};
        for (unsigned op = MEDIAN; op <= BLACK_HAT; ++op) {
            for (unsigned k = 0; k < sizeof(spans) / sizeof(spans[0]); ++k) {
                failed += !measure(op, spans[k], 0, data);
            }
            failed += !measure(op, 16, 1, data);
        }
    }
    for (unsigned i = 0; i < 6; ++i) {
        free(data[i]);
    }
    failed += !heap_caps_check_integrity_all(true);
    puts(failed ? "S3_AB_FAIL" : "S3_AB_PASS");
    fflush(stdout);
}
