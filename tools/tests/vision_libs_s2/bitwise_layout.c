/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"

#include <assert.h>
#include <string.h>

static size_t vector_calls;
static size_t vector_bytes;

static void xor_blocks(const uint8_t *left, const uint8_t *right, uint8_t *out, size_t bytes)
{
    assert(bytes && !(bytes & 15));
    assert(!(((uintptr_t)left | (uintptr_t)right | (uintptr_t)out) & 15));
    ++vector_calls;
    vector_bytes += bytes;
    for (size_t i = 0; i < bytes; ++i) {
        out[i] = left[i] ^ right[i];
    }
}

static void check_layout(size_t left_stride, size_t right_stride, size_t out_stride,
                         size_t right_offset, bool in_place, size_t calls, size_t bytes)
{
    enum { width = 19, height = 3, extent = 192 };
    _Alignas(16) uint8_t left[extent], right[extent], separate_out[extent];
    uint8_t expected[extent];
    for (size_t i = 0; i < extent; ++i) {
        left[i] = (uint8_t)(i * 19);
        right[i] = (uint8_t)(i * 37 + 13);
    }
    memset(separate_out, 0xa5, sizeof(separate_out));
    uint8_t *out = in_place ? left : separate_out;
    memcpy(expected, out, sizeof(expected));
    if (calls) {
        for (size_t y = 0; y < height; ++y) {
            for (size_t x = 0; x < width; ++x) {
                expected[y * out_stride + x] = left[y * left_stride + x] ^
                                               right[y * right_stride + x + right_offset];
            }
        }
    }
    esp_vision_libs_image_view_t source = {
        .width = width, .height = height, .format = ESP_VISION_LIBS_GRAY8,
        .data = left, .stride_bytes = left_stride, .size_bytes = sizeof(left),
    };
    esp_vision_libs_image_view_t other = {
        .width = width, .height = height, .format = ESP_VISION_LIBS_GRAY8,
        .data = right + right_offset, .stride_bytes = right_stride, .size_bytes = sizeof(right) - right_offset,
    };
    esp_vision_libs_image_buffer_t destination = {
        .width = width, .height = height, .format = ESP_VISION_LIBS_GRAY8,
        .data = out, .stride_bytes = out_stride, .capacity_bytes = extent,
    };
    vector_calls = vector_bytes = 0;
    assert(evl_image_pointwise_aligned(MATH_XOR, &source, &other, &destination, xor_blocks) == (calls != 0));
    assert(vector_calls == calls && vector_bytes == bytes);
    assert(memcmp(out, expected, sizeof(expected)) == 0);
}

static math_op_t rgb565_op;

static void rgb565_blocks(const uint8_t *left, const uint8_t *right, uint8_t *out, size_t bytes)
{
    assert(bytes && !(bytes & 15));
    assert(!(((uintptr_t)left | (uintptr_t)right | (uintptr_t)out) & 15));
    ++vector_calls;
    vector_bytes += bytes;
    const esp_vision_libs_image_view_t a = {left, bytes, bytes / 2, 1, bytes, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_image_view_t b = {right, bytes, bytes / 2, 1, bytes, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_image_buffer_t dest = {out, bytes, bytes / 2, 1, bytes, ESP_VISION_LIBS_RGB565_LE};
    evl_image_pointwise_c(rgb565_op, &a, &b, false, &dest);
}

static void check_rgb565(size_t stride, unsigned alias)
{
    enum { width = 11, height = 3, extent = 96 };
    _Alignas(16) uint8_t left[extent], right[extent], separate[extent];
    _Alignas(2) uint8_t expected[extent], unaligned[extent + 2];
    uint8_t *out = alias == 1 ? left : (alias == 2 ? right : separate);
    const esp_vision_libs_image_view_t source = {left, extent, width, height, stride, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_image_view_t other = {right, extent, width, height, stride, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_image_buffer_t destination = {out, extent, width, height, stride, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_image_buffer_t reference = {expected, extent, width, height, stride, ESP_VISION_LIBS_RGB565_LE};

    for (rgb565_op = MATH_ADD; rgb565_op <= MATH_DIFFERENCE; ++rgb565_op) {
        for (size_t i = 0; i < extent; ++i) {
            left[i] = (uint8_t)(i * 71 + 13);
            right[i] = (uint8_t)(i * 37 + 255);
        }
        memset(separate, 0xa5, sizeof(separate));
        memcpy(expected, out, sizeof(expected));
        memset(unaligned, 0xa5, sizeof(unaligned));
        memcpy(unaligned + 1, out, extent);
        evl_image_pointwise_c(rgb565_op, &source, &other, false, &reference);
        esp_vision_libs_image_buffer_t unaligned_output = reference;
        unaligned_output.data = unaligned + 1;
        evl_image_pointwise_c(rgb565_op, &source, &other, false, &unaligned_output);
        assert(memcmp(expected, unaligned + 1, extent) == 0);
        assert(unaligned[0] == 0xa5 && unaligned[extent + 1] == 0xa5);
        vector_calls = vector_bytes = 0;
        assert(evl_image_pointwise_aligned(rgb565_op, &source, &other, &destination, rgb565_blocks));
        size_t calls = stride == width * 2 ? 1 : height;
        assert(vector_calls == calls && vector_bytes == (calls == 1 ? 64 : 48));
        assert(memcmp(out, expected, sizeof(expected)) == 0);
    }
}

int main(void)
{
    check_layout(19, 19, 19, 0, false, 1, 48);
    check_layout(32, 48, 64, 0, false, 3, 48);
    check_layout(32, 48, 32, 0, true, 3, 48);
    check_layout(19, 19, 19, 1, false, 0, 0);
    check_layout(32, 33, 64, 0, false, 0, 0);
    for (unsigned alias = 0; alias <= 2; ++alias) {
        check_rgb565(22, alias);
        check_rgb565(32, alias);
    }
    return 0;
}
