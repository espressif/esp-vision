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
unsigned evtest_blocks(void);

enum { H = 48, LIMIT = 321 * H, PAD = 64, N = 100, WARM = 3 };

static int compare(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static bool measure(unsigned w, unsigned offset, bool rgb, bool compact, uint8_t **storage)
{
    const bool pack = w != 160;
    const unsigned pitch = w * (rgb ? 2 : 1);
    const unsigned stride = pack ? (w + 31) / 32 * 4 : pitch;
    const unsigned size = pitch * H, length = stride * H;
    const unsigned fmt = rgb ? ESP_VISION_LIBS_RGB565_LE : ESP_VISION_LIBS_GRAY8;
    uint8_t *seed = storage[0], *expected = storage[1];
    uint8_t *in = storage[2] + PAD + offset;
    uint8_t *out = compact ? in : storage[3] + PAD + offset;
    unsigned frame_blocks = 0;
    if (pack) {
        for (unsigned y = 0; y < H; ++y) {
            // Count complete aligned 16-byte input spans fully contained in this row.
            frame_blocks += ((y + 1) * pitch) / 16 - (y * pitch + 15) / 16;
        }
    } else {
        frame_blocks = (size - ((16 - offset) & 15U)) / 16;
    }
    memset(expected, 0x59, length);
    for (unsigned i = 0; i < size; ++i) {
        seed[i] = (uint8_t)(37 * i + 53);
        if (compact && i < length) {
            expected[i] = seed[i];
        }
    }
    for (unsigned i = 0; i < size; ++i) {
        if (pack) {
            uint8_t *byte = &expected[(i / w) * stride + (i % w) / 8];
            unsigned bit = 1U << (i % w % 8);
            *byte = seed[i] >= 32 && seed[i] <= 166 ? *byte | bit : *byte & ~bit;
        } else {
            expected[i] = ~seed[i];
        }
    }
    esp_vision_libs_image_view_t src = {in, size, w, H, pitch, fmt};
    esp_vision_libs_image_buffer_t dst = {out, length, w, H, stride, pack ? ESP_VISION_LIBS_GRAY1 : fmt};
    const esp_vision_libs_threshold_t range = {.low = {32}, .high = {166}};
    const esp_vision_libs_binary_config_t binary = {.thresholds = {&range, 1, false}};
    const esp_vision_libs_mask_config_t mask = {NULL};
    const esp_vision_libs_context_config_t limits = {
        .workspace_psram_bytes = 128 * 1024,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t ctx = NULL;
    if (esp_vision_libs_context_create(&limits, &ctx)) {
        return false;
    }
    int us[2][N], status = 0;
    unsigned hits[2] = {0}, blocks[2] = {0}, masks[2] = {0};
    bool exact = true, guard = true, dispatch = true;
    memset(storage[2], 0xa7, size + 3 * PAD);
    memset(storage[3], 0xa7, length + 3 * PAD);
    for (int i = -WARM; i < N; ++i) {
        for (int j = 0; j < 2; ++j) {
            int arm = (i + j + WARM) % 2;
            memcpy(in, seed, size);
            if (!compact) {
                memset(out, 0x59, length);
            }
            evtest_reset(arm);
            int64_t start = esp_timer_get_time();
            status |= pack ? esp_vision_libs_image_binary(ctx, &src, NULL, &binary, &dst) :
                      esp_vision_libs_image_invert(ctx, &src, NULL, &mask, &dst);
            int elapsed = (int)(esp_timer_get_time() - start);
            const bool active = arm != 0;
            dispatch &= evtest_hits() == (active ? pack ? H : 1 : 0) &&
                        evtest_blocks() == (active ? frame_blocks : 0) &&
                        evtest_mask() == (active ? 1U << (pack ? 14 : 18) : 0);
            if (i >= 0) {
                us[arm][i] = elapsed;
                hits[arm] += evtest_hits();
                blocks[arm] += evtest_blocks();
                masks[arm] |= evtest_mask();
            }
            exact &= !memcmp(expected, out, length);
            const unsigned preserved = compact ? length : 0;
            guard &= !memcmp(in + preserved, seed + preserved, size - preserved);
            for (unsigned k = 0; k < PAD; ++k) {
                guard &= (in - PAD)[k] == 0xa7 && in[size + k] == 0xa7 &&
                         (compact || ((out - PAD)[k] == 0xa7 && out[length + k] == 0xa7));
            }
        }
        if (!(i % 8)) {
            vTaskDelay(2);
        }
    }
    for (int a = 0; a < 2; ++a) {
        qsort(us[a], N, sizeof(int), compare);
    }
    esp_vision_libs_memory_info_t mem = {0};
    status |= esp_vision_libs_context_get_memory_info(ctx, &mem);
    status |= esp_vision_libs_context_destroy(&ctx);
    printf("S3_INVERT name=%s w=%u h=%d offset=%u n=%d a50=%d a95=%d b50=%d b95=%d "
           "ahit=%u bhit=%u amask=%u bmask=%u ablocks=%u bblocks=%u status=%d exact=%d guard=%d "
           "dispatch=%d wi=%zu wp=%zu stack_free=%u\n",
           compact ? "pack.inplace" : pack ? "pack.edge" : rgb ? "invert.rgb" : "invert.gray", w, H, offset, N,
           us[0][49], us[0][94], us[1][49], us[1][94], hits[0], hits[1], masks[0], masks[1],
           blocks[0], blocks[1], status, exact, guard, dispatch, mem.workspace_internal_high_water,
           mem.workspace_psram_high_water, (unsigned)uxTaskGetStackHighWaterMark(NULL));
    return exact && guard && dispatch && !status;
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(5000));
    printf("S3_AB_START mode=DI core=%d mhz=%u psram=%u elf=", xPortGetCoreID(),
           CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, CONFIG_SPIRAM_SPEED);
    const esp_app_desc_t *desc = esp_app_get_description();
    for (unsigned i = 0; i < sizeof(desc->app_elf_sha256); ++i) {
        printf("%02x", desc->app_elf_sha256[i]);
    }
    puts("");
    uint8_t *storage[4] = {0};
    unsigned failed = 0;
    for (unsigned i = 0; i < 4; ++i) {
        storage[i] = heap_caps_aligned_alloc(PAD, LIMIT + 3 * PAD, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        failed += !storage[i];
    }
    if (!failed) {
        for (int rgb = 0; rgb <= 1; ++rgb) {
            failed += !measure(160, 0, rgb, false, storage);
            failed += !measure(160, 2, rgb, false, storage);
        }
        static const unsigned widths[] = {159, 319, 321};
        for (unsigned i = 0; i < sizeof(widths) / sizeof(widths[0]); ++i) {
            failed += !measure(widths[i], 0, false, false, storage);
            failed += !measure(widths[i], 0, false, true, storage);
        }
    }
    for (unsigned i = 0; i < 4; ++i) {
        free(storage[i]);
    }
    failed += !heap_caps_check_integrity_all(true);
    puts(failed ? "S3_AB_FAIL" : "S3_AB_PASS");
    fflush(stdout);
}
