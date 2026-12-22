/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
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

// Emulate aligned vector loads followed by two byte stores per block.
void evl_pie_threshold_blocks(const uint8_t *source, uint8_t *out, size_t pixels,
                              unsigned low, unsigned high, bool invert)
{
    assert(pixels && !(((uintptr_t)source | pixels) & 15));
    ++calls;
    for (size_t i = 0; i < pixels; i += 16) {
        unsigned bits = 0;
        for (unsigned j = 0; j < 16; ++j) {
            unsigned v = source[i + j];
            bits |= ((v >= low && v <= high) != invert) << j;
        }
        *out++ = bits;
        *out++ = bits >> 8;
    }
}

static void check(unsigned width, unsigned offset, bool compact, bool invert)
{
    enum { HEIGHT = 16, SIZE = 336 * HEIGHT + 32 };
    _Alignas(16) uint8_t input[SIZE], separate[SIZE], expected[SIZE];
    const unsigned stride = ((width + 31) / 32) * 4;
    uint8_t *base = compact ? input : separate;
    const esp_vision_libs_image_view_t src = {input + offset, width * HEIGHT, width, HEIGHT, width, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t dst = {base + offset, stride * HEIGHT, width, HEIGHT, stride, ESP_VISION_LIBS_GRAY1};
    const esp_vision_libs_threshold_t threshold = {.low = {32}, .high = {166}};
    const esp_vision_libs_binary_config_t cfg = {.thresholds = {&threshold, 1, invert}};
    for (unsigned i = 0; i < SIZE; ++i) {
        input[i] = (uint8_t)(i * 57);
    }
    memset(separate, 0xa5, SIZE);
    memcpy(expected, base, SIZE);
    unsigned hits = 0;
    for (unsigned y = 0; y < HEIGHT; ++y) {
        unsigned start = offset + y * width;
        hits += width >= 64 || (width >= 16 && start % 16 == 0);
        for (unsigned x = 0; x < width; ++x) {
            unsigned v = input[start + x];
            unsigned mask = 1U << (x % 8);
            uint8_t *byte = expected + offset + y * stride + x / 8;
            *byte = (*byte & ~mask) | (((v >= 32 && v <= 166) != invert) ? mask : 0);
        }
    }
    calls = 0;
    assert(esp_vision_libs_image_binary(NULL, &src, NULL, &cfg, &dst) == ESP_VISION_LIBS_OK);
    assert(calls == hits);
    assert(memcmp(base, expected, SIZE) == 0);
}

int main(void)
{
    const unsigned widths[] = {7, 16, 63, 64, 65, 159, 160, 319, 320, 321};
    for (unsigned w = 0; w < sizeof(widths) / sizeof(*widths); ++w) {
        for (unsigned offset = 0; offset < 16; ++offset) {
            for (unsigned invert = 0; invert < 2; ++invert) {
                check(widths[w], offset, false, invert);
                check(widths[w], offset, true, invert);
            }
        }
    }
    return 0;
}
