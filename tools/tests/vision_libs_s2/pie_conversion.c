/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include <assert.h>
#include <string.h>
#include "conversion_pie.h"
#include "esp_vision_libs_context.h"

enum { HEIGHT = 5, STORAGE = 704 * HEIGHT + 64 };
static _Alignas(16) uint8_t input[STORAGE], output[STORAGE], expected[STORAGE];
static const uint8_t *next_input[HEIGHT];
static uint8_t *next_output[HEIGHT];
static size_t next_pixels[HEIGHT];
static unsigned calls, rows, dst_bytes;
static bool enabled;
static unsigned yields;

uint64_t test_conversion_clock(void)
{
    static uint64_t now;
    now += 10000;
    return now;
}

void test_conversion_yield(void)
{
    ++yields;
}

bool evl_pie_task_allowed(void)
{
    return enabled;
}

// Check the vector spans against an exhaustive alignment search. The scalar
// reference supplies their pixels so any gaps and wrong tails remain visible.
static void convert(const uint8_t *src, uint8_t *dst, size_t pixels)
{
    assert(enabled && calls < rows);
    assert(src == next_input[calls] && dst == next_output[calls] && pixels == next_pixels[calls]);
    memcpy(dst, expected + (dst - output), pixels * dst_bytes);
    ++calls;
}

#define KERNEL(name) \
    void evl_pie_##name##_blocks(const uint8_t *src, uint8_t *dst, size_t pixels) \
    { convert(src, dst, pixels); }

KERNEL(gray8_to_rgb565)
KERNEL(rgb565_to_gray8)
KERNEL(yuv422_to_gray8)
KERNEL(yuyv422_to_rgb565)
KERNEL(yvyu422_to_rgb565)

static void check(esp_vision_libs_context_t ctx, esp_vision_libs_pixel_format_t from,
                  esp_vision_libs_pixel_format_t to, unsigned width, unsigned left,
                  unsigned src_offset, unsigned dst_offset, unsigned pad)
{
    const unsigned src_bytes = from == ESP_VISION_LIBS_GRAY8 ? 1 : 2;
    dst_bytes = to == ESP_VISION_LIBS_GRAY8 ? 1 : 2;
    const bool pairs = src_bytes == 2 && dst_bytes == 2;
    const unsigned src_stride = (left + width) * src_bytes + pad;
    const unsigned dst_stride = width * dst_bytes + pad;
    uint8_t *src = input + 16 + src_offset;
    uint8_t *dst = output + 16 + dst_offset;
    const esp_vision_libs_image_view_t image = {src, src_stride * HEIGHT, left + width, HEIGHT, src_stride, from};
    const esp_vision_libs_rect_t roi = {left, 0, width, HEIGHT};
    esp_vision_libs_image_buffer_t result = {expected + 16 + dst_offset, dst_stride * HEIGHT, width, HEIGHT, dst_stride, to};
    memset(expected, 0xa5, STORAGE);
    enabled = false;
    assert(esp_vision_libs_image_convert(ctx, &image, &roi, &result) == ESP_VISION_LIBS_OK);

    // The mock vector kernel copies the scalar result. Check the two
    // grayscale conversions independently, including unaligned row tails.
    if (from == ESP_VISION_LIBS_GRAY8 || (to == ESP_VISION_LIBS_GRAY8 && from != ESP_VISION_LIBS_RGB565_LE)) {
        for (unsigned y = 0; y < HEIGHT; ++y) {
            const uint8_t *in = src + y * src_stride + left * src_bytes;
            const uint8_t *out = expected + 16 + dst_offset + y * dst_stride;
            for (unsigned x = 0; x < width; ++x) {
                if (from == ESP_VISION_LIBS_GRAY8) {
                    unsigned gray = in[x];
                    unsigned rgb = ((gray >> 3) << 11) | ((gray >> 2) << 5) | (gray >> 3);
                    assert((out[2 * x] | ((unsigned)out[2 * x + 1] << 8)) == rgb);
                } else {
                    assert(out[x] == in[2 * x]);
                }
            }
        }
    }

    calls = rows = 0;
    for (unsigned y = 0; y < HEIGHT; ++y) {
        for (unsigned x = 0; x + 16 <= width && (!x || width >= 64); ++x) {
            const uint8_t *in = src + src_stride * y + (left + x) * src_bytes;
            uint8_t *out = dst + dst_stride * y + x * dst_bytes;
            if ((pairs && ((left | x) & 1)) || (((uintptr_t)in | (uintptr_t)out) & 15)) {
                continue;
            }
            next_input[rows] = in;
            next_output[rows] = out;
            next_pixels[rows++] = (width - x) & ~15U;
            break;
        }
    }
    enabled = true;
    memset(output, 0xa5, STORAGE);
    result.data = dst;
    assert(esp_vision_libs_image_convert(ctx, &image, &roi, &result) == ESP_VISION_LIBS_OK);
    assert(calls == rows && !memcmp(output, expected, STORAGE));
    result.capacity_bytes = 1;
    assert(esp_vision_libs_image_convert(ctx, &image, &roi, &result) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    assert(calls == rows && !memcmp(output, expected, STORAGE));
}

int main(void)
{
    const esp_vision_libs_context_config_t limits = {.persistent_internal_limit = 4096, .total_peak_internal_limit = 4096};
    esp_vision_libs_context_t ctx = NULL;
    assert(esp_vision_libs_context_create(&limits, &ctx) == ESP_VISION_LIBS_OK);
    // Exercise two complete eight-row batches and a partial one. The test
    // clock makes every timer check reach the cooperative yield threshold.
    for (unsigned w = 63; w <= 64; ++w) {
        const esp_vision_libs_image_view_t src = {input, w * 17, w, 17, w, ESP_VISION_LIBS_GRAY8};
        esp_vision_libs_image_buffer_t dst = {output, 2 * w * 17, w, 17, 2 * w, ESP_VISION_LIBS_RGB565_LE};
        yields = 0;
        assert(esp_vision_libs_image_convert(ctx, &src, NULL, &dst) == ESP_VISION_LIBS_OK);
#if defined(CONFIG_IDF_TARGET_ESP32P4)
        assert(yields == (w < 64 ? 2 : 17));
#else
        assert(yields == 17);
#endif
    }
    const unsigned widths[] = {1, 2, 15, 16, 63, 64, 65, 159, 160, 319, 320, 321};
    const esp_vision_libs_pixel_format_t formats[] = {
        ESP_VISION_LIBS_GRAY8, ESP_VISION_LIBS_RGB565_LE, ESP_VISION_LIBS_YUYV422, ESP_VISION_LIBS_YVYU422
    };
    for (unsigned i = 0; i < STORAGE; ++i) {
        input[i] = (uint8_t)(i * 37 + i / 29);
    }
    for (unsigned i = 0; i < 4; ++i) {
        for (unsigned j = 0; j < 2; ++j) {
            if (i == j) {
                continue;
            }
            for (unsigned w = 0; w < sizeof(widths) / sizeof(widths[0]); ++w) {
                for (unsigned a = 0; a < 16; ++a) {
                    for (unsigned b = 0; b < 16; ++b) {
                        check(ctx, formats[i], formats[j], widths[w], 0, a, b, 0);
                        check(ctx, formats[i], formats[j], widths[w], 1, a, b, 3);
                        check(ctx, formats[i], formats[j], widths[w], 2, a, b, 4);
                    }
                }
            }
        }
    }
    for (unsigned i = 0; i < STORAGE; ++i) {
        assert(input[i] == (uint8_t)(i * 37 + i / 29));
    }
    assert(esp_vision_libs_context_destroy(&ctx) == ESP_VISION_LIBS_OK);
    return 0;
}
