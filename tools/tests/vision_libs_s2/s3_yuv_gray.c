/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "image_backend.h"
#include "esp_vision_libs_context.h"

static unsigned calls;
static bool pinned;

bool evl_xtensa_pie_task_allowed(void)
{
    return pinned;
}

// The target test checks CP3 instructions. Here check the dispatcher and scalar tail.
void evl_s3_yuv422_gray_blocks(const uint8_t *src, uint8_t *out, uint32_t pixels)
{
    assert(pinned && pixels && !(((uintptr_t)src | (uintptr_t)out | pixels) & 15U));
    for (unsigned i = 0; i < pixels; ++i) {
        out[i] = src[2 * i];
    }
    ++calls;
}

void evl_s3_gray_rgb565_blocks(const uint8_t *src, uint8_t *out, uint32_t pixels)
{
    (void)src;
    (void)out;
    (void)pixels;
    abort();
}

void evl_s3_rgb565_gray_blocks(const uint8_t *src, uint8_t *out, uint32_t pixels)
{
    evl_s3_gray_rgb565_blocks(src, out, pixels);
}

int main(void)
{
    const esp_vision_libs_context_config_t limits = {.persistent_internal_limit = 4096, .total_peak_internal_limit = 4096};
    esp_vision_libs_context_t ctx = NULL;
    assert(esp_vision_libs_context_create(&limits, &ctx) == ESP_VISION_LIBS_OK);
    _Alignas(16) uint8_t src[3 * 96 + 16], dst[3 * 48 + 16], expected[sizeof(dst)];
    for (unsigned i = 0; i < sizeof(src); ++i) {
        src[i] = (uint8_t)(i * 31 + i / 3);
    }
    for (unsigned layout = 0; layout < 6; ++layout) {
        pinned = layout != 1;
        const unsigned offset = layout == 2 ? 2 : 0, start = layout == 3 ? 1 : 0;
        const unsigned ss = layout == 4 ? 94 : 96, ds = layout == 5 ? 47 : 48;
        for (unsigned w = 15; w <= 33; ++w) {
            for (unsigned order = 0; order < 2; ++order) {
                const esp_vision_libs_image_view_t image = {
                    src + offset, ss * 3, w + 1, 3, ss, order ? ESP_VISION_LIBS_YUYV422 : ESP_VISION_LIBS_YVYU422
                };
                const esp_vision_libs_rect_t roi = {0, 0, w, 3};
                esp_vision_libs_image_buffer_t result = {dst + start, ds * 3, w, 3, ds, ESP_VISION_LIBS_GRAY8};
                memset(dst, 0xa5, sizeof(dst));
                memset(expected, 0xa5, sizeof(expected));
                for (unsigned y = 0; y < 3; ++y) {
                    for (unsigned x = 0; x < w; ++x) {
                        expected[start + y * ds + x] = src[offset + y * ss + 2 * x];
                    }
                }
                calls = 0;
                assert(esp_vision_libs_image_convert(ctx, &image, &roi, &result) == ESP_VISION_LIBS_OK);
                assert(calls == (!layout && w >= 16 ? 3 : 0));
                assert(memcmp(dst, expected, sizeof(dst)) == 0);
            }
        }
    }
    assert(esp_vision_libs_context_destroy(&ctx) == ESP_VISION_LIBS_OK);
    return 0;
}
