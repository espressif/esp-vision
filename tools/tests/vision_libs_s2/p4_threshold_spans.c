/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <assert.h>
#include <string.h>
#include "image_backend.h"

static unsigned calls;

bool evl_pie_task_allowed(void)
{
    return true;
}

void evl_pie_threshold_gray8(const uint8_t *source, uint8_t *out, size_t pixels,
                             unsigned low, unsigned high, bool invert)
{
    assert(pixels && !(((uintptr_t)source | (uintptr_t)out | pixels) & 15));
    ++calls;
    for (size_t x = 0; x < pixels; ++x) {
        out[x] = ((source[x] >= low && source[x] <= high) != invert) ? 255 : 0;
    }
}

void evl_pie_threshold_blocks(const uint8_t *source, uint8_t *out, size_t pixels,
                              unsigned low, unsigned high, bool invert)
{
    (void)source;
    (void)out;
    (void)pixels;
    (void)low;
    (void)high;
    (void)invert;
    assert(false);
}

static void check(unsigned width, unsigned src_offset, unsigned dst_offset, bool inplace, bool invert)
{
    enum { HEIGHT = 8, SIZE = 352 * HEIGHT + 64 };
    _Alignas(16) uint8_t input[SIZE], output[SIZE], expected[SIZE];
    unsigned stride = width + 1, dst_stride = inplace ? stride : width + 3;
    uint8_t *base = inplace ? input : output;
    const esp_vision_libs_image_view_t src = {input + src_offset, stride * HEIGHT, width, HEIGHT, stride, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t dst = {base + dst_offset, dst_stride * HEIGHT, width, HEIGHT, dst_stride, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_threshold_t threshold = {.low = {32}, .high = {166}};
    const esp_vision_libs_binary_config_t cfg = {.thresholds = {&threshold, 1, invert}};
    for (unsigned i = 0; i < SIZE; ++i) {
        input[i] = (uint8_t)(i * 57);
    }
    memset(output, 0xa5, SIZE);
    memcpy(expected, base, SIZE);
    unsigned hits = 0;
    for (unsigned y = 0; y < HEIGHT; ++y) {
        unsigned a = src_offset + y * stride, b = dst_offset + y * dst_stride;
        hits += width >= 64 && a % 16 == b % 16;
        for (unsigned x = 0; x < width; ++x) {
            unsigned v = input[a + x];
            expected[b + x] = ((v >= 32 && v <= 166) != invert) ? 255 : 0;
        }
    }
    calls = 0;
    assert(esp_vision_libs_image_binary(NULL, &src, NULL, &cfg, &dst) == ESP_VISION_LIBS_OK);
    assert(calls == hits);
    assert(memcmp(base, expected, SIZE) == 0);
}

int main(void)
{
    const unsigned widths[] = {63, 64, 159, 160, 319, 320, 321};
    for (unsigned w = 0; w < sizeof(widths) / sizeof(*widths); ++w) {
        for (unsigned src = 0; src < 16; ++src) {
            for (unsigned inv = 0; inv < 2; ++inv) {
                check(widths[w], src, src, true, inv);
                for (unsigned dst = 0; dst < 16; ++dst) {
                    check(widths[w], src, dst, false, inv);
                }
            }
        }
    }
    return 0;
}
