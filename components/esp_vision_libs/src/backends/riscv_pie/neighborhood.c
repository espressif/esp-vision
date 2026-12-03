/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"

#if defined(ESP_VISION_LIBS_RISCV_PIE_MEDIAN)
void evl_pie_gray3_median_blocks(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                                 uint8_t *output, size_t blocks);
void evl_pie_gray3_rank_blocks(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                               uint8_t *output, size_t blocks, int rank);
#endif
#if defined(ESP_VISION_LIBS_RISCV_PIE_MORPHOLOGY)
void evl_pie_gray3_erode_blocks(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                                uint8_t *output, size_t blocks, int limit);
void evl_pie_gray3_dilate_blocks(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                                 uint8_t *output, size_t blocks, int limit);
void evl_pie_rgb565_erode_blocks(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                                 uint8_t *output, size_t blocks, int limit);
void evl_pie_rgb565_dilate_blocks(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                                  uint8_t *output, size_t blocks, int limit);
#endif

evl_pie_gray3_span_t evl_pie_gray3_row(
    filter_op_t op, int cutoff, const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
    uint8_t *output, size_t width, size_t begin, size_t end)
{
    const evl_pie_gray3_span_t fallback = {0};
    if (width < 48 || (((uintptr_t)top | (uintptr_t)center | (uintptr_t)bottom | (uintptr_t)output) & 15)) {
        return fallback;
    }
    const size_t first = begin < 16 ? 16 : (begin + 15) & ~(size_t)15;
    const size_t active_end = (width & ~(size_t)15) - 16;
    const size_t aligned_end = end & ~(size_t)15;
    const size_t last = aligned_end < active_end ? aligned_end : active_end;
    if (first >= last) {
        return fallback;
    }
    const size_t preceding = first - 16;
    const size_t blocks = (last - first) / 16;
    switch (op) {
#if defined(ESP_VISION_LIBS_RISCV_PIE_MEDIAN)
    case FILTER_MEDIAN:
        if (cutoff < 1 || cutoff > 9 || !evl_pie_task_allowed()) {
            return fallback;
        }
        if (cutoff == 4) {
            evl_pie_gray3_median_blocks(top + preceding, center + preceding, bottom + preceding, output + first, blocks);
        } else {
            evl_pie_gray3_rank_blocks(top + preceding, center + preceding, bottom + preceding, output + first, blocks, cutoff);
        }
        break;
#endif
#if defined(ESP_VISION_LIBS_RISCV_PIE_MORPHOLOGY)
    case FILTER_ERODE:
    case FILTER_DILATE:
        if (cutoff < 0 || cutoff > 9 || !evl_pie_task_allowed()) {
            return fallback;
        }
        if (op == FILTER_ERODE) {
            evl_pie_gray3_erode_blocks(top + preceding, center + preceding, bottom + preceding, output + first, blocks, cutoff - 8);
        } else {
            evl_pie_gray3_dilate_blocks(top + preceding, center + preceding, bottom + preceding, output + first, blocks, -cutoff);
        }
        break;
#endif
    default:
        return fallback;
    }
    return (evl_pie_gray3_span_t) {
        first, last
    };
}

#if defined(ESP_VISION_LIBS_RISCV_PIE_MORPHOLOGY)
evl_pie_gray3_span_t evl_pie_rgb565_morph_row(
    filter_op_t op, int cutoff, const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
    uint8_t *output, size_t width, size_t begin, size_t end)
{
    const evl_pie_gray3_span_t fallback = {0};
    if ((op != FILTER_ERODE && op != FILTER_DILATE) || cutoff < 0 || cutoff > 9 ||
            width < 24 || (((uintptr_t)top | (uintptr_t)center | (uintptr_t)bottom | (uintptr_t)output) & 15)) {
        return fallback;
    }
    const size_t first = begin < 8 ? 8 : (begin + 7) & ~(size_t)7;
    const size_t active_end = (width & ~(size_t)7) - 8;
    const size_t aligned_end = end & ~(size_t)7;
    const size_t last = aligned_end < active_end ? aligned_end : active_end;
    if (first >= last || !evl_pie_task_allowed()) {
        return fallback;
    }
    const size_t preceding = (first - 8) * 2;
    const size_t blocks = (last - first) / 8;
    if (op == FILTER_ERODE) {
        evl_pie_rgb565_erode_blocks(top + preceding, center + preceding, bottom + preceding, output + first * 2,
                                    blocks, cutoff - 8);
    } else {
        evl_pie_rgb565_dilate_blocks(top + preceding, center + preceding, bottom + preceding, output + first * 2,
                                     blocks, -cutoff);
    }
    return (evl_pie_gray3_span_t) {
        first, last
    };
}
#endif
