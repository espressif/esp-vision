/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"

#include <string.h>

void evl_pie_gaussian_gray3_blocks(const uint8_t *top, const uint8_t *middle, const uint8_t *bottom,
                                   uint8_t *out, size_t blocks);

static void gaussian_border(const uint8_t *top, const uint8_t *middle, const uint8_t *bottom,
                            uint8_t *out, size_t width, size_t begin, size_t end)
{
    for (size_t x = begin; x < end; ++x) {
        const size_t left = x ? x - 1 : x;
        const size_t right = x + (x + 1 < width);
        const unsigned a = top[left] + 2 * top[x] + top[right];
        const unsigned b = middle[left] + 2 * middle[x] + middle[right];
        const unsigned c = bottom[left] + 2 * bottom[x] + bottom[right];
        out[x] = (a + 2 * b + c) >> 4;
    }
}

bool evl_pie_gaussian_gray3(const esp_vision_libs_image_view_t *source, uint8_t *scratch,
                            esp_vision_libs_image_buffer_t *destination)
{
    const size_t width = source->width;
    const uint8_t *pixels = source->data;
    uint8_t *output = destination->data;
    if (width < 48 || ((width | source->stride_bytes | destination->stride_bytes |
                        (uintptr_t)pixels | (uintptr_t)output | (uintptr_t)scratch) & 15) ||
            !evl_pie_task_allowed()) {
        return false;
    }
    const bool in_place = pixels == output;
    uint64_t last_yield = evl_port_now_us();
    for (size_t y = 0; y < source->height; ++y) {
        const uint8_t *middle = pixels + y * source->stride_bytes;
        const uint8_t *top = y ? middle - source->stride_bytes : middle;
        const uint8_t *bottom = y + 1 < source->height ? middle + source->stride_bytes : middle;
        uint8_t *row = in_place ? scratch + (y & 1) * width : output + y * destination->stride_bytes;

        // Aligned neighbors are loaded on both sides of every vector.
        gaussian_border(top, middle, bottom, row, width, 0, 16);
        evl_pie_gaussian_gray3_blocks(top, middle, bottom, row + 16, width / 16 - 2);
        gaussian_border(top, middle, bottom, row, width, width - 16, width);

        // Compute this row before publishing the previous one, while its input is still live.
        if (in_place && y) {
            memcpy(output + (y - 1) * destination->stride_bytes, scratch + ((y - 1) & 1) * width, width);
        }
        const uint64_t now = evl_port_now_us();
        if (now - last_yield >= UINT64_C(10000)) {
            evl_port_yield();
            last_yield = evl_port_now_us();
        }
    }
    if (in_place) {
        const size_t last = source->height - 1;
        memcpy(output + last * destination->stride_bytes, scratch + (last & 1) * width, width);
    }
    return true;
}
