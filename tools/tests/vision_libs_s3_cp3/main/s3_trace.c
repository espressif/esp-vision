/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "image_backend.h"

// Only the foreground task dispatches Libs during this diagnostic.
static bool enabled;
static unsigned calls, kernels, blocks;

void evtest_reset(int enable)
{
    enabled = enable;
    calls = kernels = blocks = 0;
}

unsigned evtest_hits(void)
{
    return calls;
}

unsigned evtest_mask(void)
{
    return kernels;
}

unsigned evtest_blocks(void)
{
    return blocks;
}

bool __real_evl_xtensa_pie_task_allowed(void);
bool __wrap_evl_xtensa_pie_task_allowed(void)
{
    return enabled && __real_evl_xtensa_pie_task_allowed();
}

// The bitwise front-end calls task_allowed from its own translation unit.
#define BITWISE_ARGS math_op_t op, const esp_vision_libs_image_view_t *a, \
    const esp_vision_libs_image_view_t *b, esp_vision_libs_image_buffer_t *out
bool __real_evl_xtensa_pie_bitwise(BITWISE_ARGS);
bool __wrap_evl_xtensa_pie_bitwise(BITWISE_ARGS)
{
    return enabled && __real_evl_xtensa_pie_bitwise(op, a, b, out);
}

#define TRACE(index, name, args, params, count) \
    void __real_evl_ ## name args; \
    void __wrap_evl_ ## name args { \
        __real_evl_ ## name params; \
        calls++; \
        kernels |= 1U << (index); \
        blocks += (count); \
    }

#define POINT(index, name) TRACE(index, name, (const uint8_t *a, const uint8_t *b, uint8_t *d, size_t n), \
                                  (a, b, d, n), n / 16)
POINT(MATH_AND, s3_pie_and)
POINT(MATH_NAND, s3_pie_nand)
POINT(MATH_OR, s3_pie_or)
POINT(MATH_NOR, s3_pie_nor)
POINT(MATH_XOR, s3_pie_xor)
POINT(MATH_XNOR, s3_pie_xnor)
POINT(MATH_ADD, s3_rgb565_add)
POINT(MATH_SUB, s3_rgb565_sub)
POINT(MATH_RSUB, s3_rgb565_rsub)
POINT(MATH_MIN, s3_rgb565_min)
POINT(MATH_MAX, s3_rgb565_max)
POINT(MATH_DIFFERENCE, s3_rgb565_difference)

TRACE(12, s3_gray_rgb565_blocks, (const uint8_t *a, uint8_t *d, uint32_t n), (a, d, n), n / 16)
TRACE(13, s3_rgb565_gray_blocks, (const uint8_t *a, uint8_t *d, uint32_t n), (a, d, n), n / 16)
TRACE(19, s3_yuv422_gray_blocks, (const uint8_t *a, uint8_t *d, uint32_t n), (a, d, n), n / 16)
TRACE(14, s3_threshold_gray1_blocks,
      (const uint8_t *a, uint8_t *d, size_t n, const uint32_t bounds[8], unsigned flip),
      (a, d, n, bounds, flip), n / 16)

#define ROWS const uint8_t *a, const uint8_t *b, const uint8_t *c, uint8_t *d, size_t n
TRACE(15, s3_gray3_erode_blocks, (ROWS, uint32_t limit), (a, b, c, d, n, limit), n)
TRACE(16, s3_gray3_dilate_blocks, (ROWS, uint32_t limit), (a, b, c, d, n, limit), n)
TRACE(17, s3_gray3_median_blocks, (ROWS), (a, b, c, d, n), n)

#ifdef CONFIG_ESP_VISION_LIBS_S3_INVERT_PIE
TRACE(18, xtensa_pie_invert_blocks, (const uint8_t *a, uint8_t *d, size_t n), (a, d, n), n / 16)
#endif
