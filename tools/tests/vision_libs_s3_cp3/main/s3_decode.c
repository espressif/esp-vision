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
#include "evl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

void evtest_reset(int enable);
unsigned evtest_hits(void);
unsigned evtest_mask(void);

enum { W = 160, H = 48, AREA = W * H, GUARD = 32, N = 30, WARM = 3, VARIANTS = 16 };
static uintptr_t allocated, decoded;

void *__real_evl_port_alloc(size_t n, evl_pool_t pool);
void *__wrap_evl_port_alloc(size_t n, evl_pool_t pool)
{
    void *p = __real_evl_port_alloc(n, pool);
    if (!allocated && n == AREA && pool == EVL_POOL_PSRAM) {
        allocated = (uintptr_t)p;
    }
    return p;
}

#define TRANSFORM_ARGS esp_vision_libs_context_t ctx, const esp_vision_libs_image_view_t *src, \
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_transform_config_t *cfg, esp_vision_libs_image_buffer_t *dst
esp_vision_libs_status_t __real_esp_vision_libs_image_transform(TRANSFORM_ARGS);
esp_vision_libs_status_t __wrap_esp_vision_libs_image_transform(TRANSFORM_ARGS)
{
    decoded = (uintptr_t)src->data;
    return __real_esp_vision_libs_image_transform(ctx, src, roi, cfg, dst);
}

static int compare(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static bool measure(unsigned shape, esp_vision_libs_bytes_view_t view, uint8_t *data)
{
    const esp_vision_libs_transform_config_t transform = {
        .x_scale = 1, .y_scale = 1, .black_background = true, .rgb_channel = -1, .alpha = 255,
    };
    esp_vision_libs_image_buffer_t dst = {data + GUARD, AREA * 2, W, H, W * 2, ESP_VISION_LIBS_RGB565_LE};
    uint8_t *reference = data + GUARD * 2 + AREA * 2;
    unsigned hits = 0, aligned = 0;
    int us[2][N];
    bool exact = true, intact = true, dispatch = true;
    uintptr_t first = 0;
    for (int i = -WARM; i < N; ++i) {
        for (int j = 0; j < 2; ++j) {
            int arm = (i + WARM + j) % 2;
            allocated = decoded = 0;
            evtest_reset(arm);
            memset(data, 0xa7, AREA * 2 + GUARD * 2);
            int64_t start = esp_timer_get_time();
            int status = esp_vision_libs_image_transform_encoded(view, ESP_VISION_LIBS_GRAY8, NULL, &transform, &dst);
            int elapsed = (int)(esp_timer_get_time() - start);
            if (status || !decoded) {
                return false;
            }
            if (!first) {
                first = decoded;
            }
            if (!shape && i == -WARM && !j) {
                memcpy(reference, dst.data, AREA * 2);
            }
            const bool vector = arm && !(decoded & 15);
            dispatch &= evtest_hits() == (vector ? H : 0) && evtest_mask() == (vector ? (1U << 12) : 0);
            exact &= !memcmp(reference, dst.data, AREA * 2);
            for (unsigned k = 0; k < GUARD; ++k) {
                intact &= data[k] == 0xa7 && data[GUARD + AREA * 2 + k] == 0xa7;
            }
            if (i >= 0) {
                us[arm][i] = elapsed;
                aligned += vector;
                hits += evtest_hits();
            }
        }
        vTaskDelay(1);
    }
    for (int arm = 0; arm < 2; ++arm) {
        qsort(us[arm], N, sizeof(int), compare);
    }
    printf("S3_DECODE_ALIGN shape=%u first=%08x alloc=%08x decoded=%08x mod16=%u n=%d aligned=%u hits=%u "
           "a50=%d a95=%d b50=%d b95=%d exact=%d guard=%d dispatch=%d\n",
           shape, (unsigned)first, (unsigned)allocated, (unsigned)decoded, (unsigned)(decoded & 15), N, aligned,
           hits, us[0][14], us[0][28], us[1][14], us[1][28], exact, intact, dispatch);
    return exact && intact && dispatch;
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(5000));
    printf("S3_AB_START mode=DY core=%d mhz=%u psram=%u elf=", xPortGetCoreID(),
           CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, CONFIG_SPIRAM_SPEED);
    const esp_app_desc_t *desc = esp_app_get_description();
    for (unsigned i = 0; i < sizeof(desc->app_elf_sha256); ++i) {
        printf("%02x", desc->app_elf_sha256[i]);
    }
    puts("");
    const unsigned caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    uint8_t *data = heap_caps_aligned_alloc(64, AREA * 4 + 2 * GUARD, caps);
    void *jpeg = heap_caps_aligned_alloc(64, AREA * 2, caps);
    void *pads[VARIANTS] = {0};
    unsigned failed = !data || !jpeg;
    if (!failed) {
        for (unsigned i = 0; i < AREA; ++i) {
            data[i] = (uint8_t)(i * 37 + 53);
        }
        const esp_vision_libs_image_view_t src = {data, AREA, W, H, W, ESP_VISION_LIBS_GRAY8};
        esp_vision_libs_bytes_buffer_t result = {jpeg, AREA * 2, 0, 0};
        failed += !!esp_vision_libs_jpeg_encode_into(&src, 70, ESP_VISION_LIBS_JPEG_AUTO, &result);
        const esp_vision_libs_bytes_view_t view = {jpeg, result.size_bytes};
        for (int i = 0; i < VARIANTS; ++i) {
            pads[i] = heap_caps_malloc(64 + 4 * i, caps);
            failed += !pads[i] || !measure(i, view, data);
        }
    }
    for (int i = 0; i < VARIANTS; ++i) {
        free(pads[i]);
    }
    free(jpeg);
    free(data);
    failed += !heap_caps_check_integrity_all(true);
    puts(failed ? "S3_AB_FAIL" : "S3_AB_PASS");
    fflush(stdout);
}
