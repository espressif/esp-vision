/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <assert.h>
#include <string.h>
#include "image/image_neighborhood.c"

bool evl_image_mask_pixel(const esp_vision_libs_image_view_t *mask, int x, int y)
{
    (void)mask;
    (void)x;
    (void)y;
    assert(!"GRAY8 should use direct mask reads");
    return false;
}

int main(void)
{
    enum { WIDTH = 97, STRIDE = WIDTH + 5 };
    uint8_t top[WIDTH], center[WIDTH], bottom[WIDTH], storage[1 + 2 * STRIDE];
    uint8_t full[WIDTH], actual[WIDTH], expected[WIDTH];
    const esp_vision_libs_image_view_t mask = {
        storage + 1, 2 * STRIDE, WIDTH, 2, STRIDE, ESP_VISION_LIBS_GRAY8
    };
    uint8_t *row = storage + 1 + STRIDE;
    memset(storage, 0xff, sizeof(storage));
    for (unsigned x = 0; x < WIDTH; ++x) {
        top[x] = x * 23;
        center[x] = x * 11 + 7;
        bottom[x] = 255 - x;
    }
    const unsigned lengths[] = {0, 1, 15, 16, 17, 63, WIDTH};
    const filter_op_t ops[] = {FILTER_MEDIAN, FILTER_ERODE, FILTER_DILATE};
    for (unsigned op = 0; op < sizeof(ops) / sizeof(ops[0]); ++op) {
        const gray3_filter_t filter = {.op = ops[op], .cutoff = 4, .mask = &mask};
        gray3_row_c(top, center, bottom, full, WIDTH, 0, WIDTH, filter);
        for (unsigned i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i) {
            for (unsigned start = 0; start <= 17; ++start) {
                for (unsigned x = 0; x < WIDTH; ++x) {
                    row[x] = x >= start && x < start + lengths[i] ? 128 : 127;
                }
                for (unsigned edge = 0; edge <= 2; ++edge) {
                    memset(actual, 0xa5, sizeof(actual));
                    memcpy(expected, actual, sizeof(actual));
                    for (unsigned x = edge; x < WIDTH - edge; ++x) {
                        expected[x] = row[x] == 128 ? full[x] : center[x];
                    }
                    gray3_masked_row(top, center, bottom, actual, WIDTH, edge, WIDTH - edge, 1, filter);
                    assert(!memcmp(actual, expected, sizeof(actual)));
                }
            }
        }
    }
    return 0;
}
