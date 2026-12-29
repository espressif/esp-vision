/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <assert.h>
#include <string.h>
#include "image/image_backend.h"

static unsigned calls;
static bool allowed = true;

bool evl_pie_task_allowed(void)
{
    return allowed;
}

void evl_pie_gray8_composite_blocks(uint8_t *dst, const uint8_t *src, size_t pixels,
                                    unsigned alpha, unsigned background)
{
    assert(!(((uintptr_t)src | (uintptr_t)dst | pixels) & 15U));
    assert(pixels >= 64 && alpha == 129 && background == 127);
    ++calls;
    for (size_t i = 0; i < pixels; ++i) {
        dst[i] = (src[i] * alpha + dst[i] * background) >> 8;
    }
}

static void blend(unsigned width, unsigned so, unsigned dest)
{
    _Alignas(16) uint8_t src[192], dst[192], expected[192];
    memset(dst, 0xad, sizeof(dst));
    memcpy(expected, dst, sizeof(dst));
    for (unsigned i = 0; i < width; ++i) {
        src[so + i] = i * 13;
        expected[dest + i] = (src[so + i] * 129 + 0xad * 127) / 256;
    }
    const esp_vision_libs_image_view_t view = {src + so, width, width, 1, width, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &view};
    esp_vision_libs_image_buffer_t out = {dst + dest, width, width, 1, width, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_math_config_t config = {
        .transform = {.alpha = 128, .x_scale = 1, .y_scale = 1, .aspect = ESP_VISION_LIBS_ASPECT_EXPLICIT, .rgb_channel = -1}
    };
    calls = 0;
    assert(evl_image_draw_composite(NULL, &operand, &config, &out, width, 1) == ESP_VISION_LIBS_OK);
    assert(!memcmp(dst, expected, sizeof(dst)));
    assert(calls == (allowed && so == dest && width >= (so ? 80U : 64U)));
}

static void copy_rows(int x, int y, unsigned pad, bool masked)
{
    enum { W = 320, H = 240, SIZE = (W * 2 + 8) * H + 16 };
    static uint8_t src[SIZE], dst[SIZE], expected[SIZE], selection[W * H];
    const unsigned ss = W * 2 + pad, ds = W * 2 + 2 * pad;
    for (unsigned i = 0; i < SIZE; ++i) {
        src[i] = i * 29 + i / 256;
    }
    memset(dst, 0xad, SIZE);
    memcpy(expected, dst, SIZE);
    for (int j = 0; j < H; ++j) {
        for (int i = 0; i < W; ++i) {
            const int u = i - x, v = j - y;
            selection[j * W + i] = (j + i) % 3 ? 128 : 127;
            if (u >= 0 && u < W && v >= 0 && v < H && (!masked || selection[j * W + i] >= 128)) {
                memcpy(expected + 2 + j * ds + i * 2, src + 2 + v * ss + u * 2, 2);
            }
        }
    }
    const esp_vision_libs_image_view_t mask = {selection, sizeof(selection), W, H, W, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t view = {src + 2, ss * H, W, H, ss, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &view};
    esp_vision_libs_image_buffer_t out = {dst + 2, ds * H, W, H, ds, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_math_config_t config = {
        .x = x, .y = y,
        .transform = {
            .alpha = 255, .x_scale = 1, .y_scale = 1, .aspect = ESP_VISION_LIBS_ASPECT_EXPLICIT,
            .rgb_channel = -1, .mask = masked ? &mask : NULL
        }
    };
    assert(evl_image_draw_composite(NULL, &operand, &config, &out, W, H) == ESP_VISION_LIBS_OK);
    assert(!memcmp(dst, expected, SIZE));
    for (unsigned i = 0; i < SIZE; ++i) {
        assert(src[i] == (uint8_t)(i * 29 + i / 256));
    }
}

int main(void)
{
    const unsigned widths[] = {63, 64, 79, 80, 81, 160};
    for (unsigned i = 0; i < sizeof(widths) / sizeof(widths[0]); ++i) {
        for (unsigned a = 0; a < 16; ++a) {
            for (unsigned b = 0; b < 16; ++b) {
                blend(widths[i], a, b);
            }
        }
    }
    allowed = false;
    blend(160, 2, 2);
    copy_rows(0, 0, 0, false);
    copy_rows(0, 5, 0, false);
    copy_rows(0, -5, 0, false);
    copy_rows(1, 0, 0, false);
    copy_rows(-1, 0, 0, false);
    copy_rows(0, 0, 4, false);
    copy_rows(0, 0, 0, true);
    return 0;
}
