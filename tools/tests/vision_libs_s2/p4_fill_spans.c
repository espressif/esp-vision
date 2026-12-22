/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <assert.h>
#include <string.h>
#include "backends/imlib/image/image_drawing.c"

static unsigned calls;

bool evl_pie_task_allowed(void)
{
    return true;
}

void evl_pie_fill_bytes(uint8_t *out, size_t bytes, uint32_t word)
{
    assert(!((uintptr_t)out & 15) && bytes && !(bytes & 15));
    ++calls;
    for (size_t i = 0; i < bytes; ++i) {
        out[i] = (uint8_t)(word >> (8 * (i & 3)));
    }
}

int main(void)
{
    enum { WIDTH = 112, HEIGHT = 3, LINE = 16 };
    _Alignas(LINE) uint8_t actual[2 * WIDTH * HEIGHT + 3 * LINE];
    uint8_t expected[sizeof(actual)];
    for (int padding = 0; padding <= 1; ++padding) {
        for (int step = 1; step <= 2; ++step) {
            const int stride = WIDTH * step + padding;
            const int color = step == 1 ? 0x35 : 0xa735;
            for (int offset = 0; offset < LINE; ++offset) {
                const int base = LINE + offset;
                esp_vision_libs_image_buffer_t dst = {
                    actual + base, stride * HEIGHT, WIDTH, HEIGHT, stride,
                    step == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE
                };
                for (int x = -3; x < 32; ++x) {
                    for (int width = 1; width <= WIDTH + 4; ++width) {
                        memset(actual, 0x69, sizeof(actual));
                        memcpy(expected, actual, sizeof(actual));
                        const esp_vision_libs_rect_t roi = {x, 1, width, HEIGHT};
                        const int left = x < 0 ? 0 : x;
                        const int right = x + width > WIDTH ? WIDTH : x + width;
                        for (int y = 1; y < HEIGHT; ++y) {
                            for (int i = left; i < right; ++i) {
                                const int index = base + stride * y + i * step;
                                expected[index] = (uint8_t)color;
                                if (step == 2) {
                                    expected[index + 1] = color >> 8;
                                }
                            }
                        }
                        calls = 0;
                        fill_rectangle(&dst, &roi, color);
                        assert(!memcmp(actual, expected, sizeof(actual)));
                        unsigned eligible = 0;
                        for (int y = 1; y < HEIGHT; ++y) {
                            if ((right - left) * step >= 64 && (base + stride * y) % step == 0) {
                                ++eligible;
                            }
                        }
                        if (!padding && offset && offset % step == 0 && left == 0 && right == WIDTH) {
                            eligible = 1;
                        }
                        assert(calls == eligible);
                    }
                }
            }
        }
    }
    return 0;
}
