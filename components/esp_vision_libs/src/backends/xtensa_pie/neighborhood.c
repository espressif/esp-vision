/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"

#if defined(ESP_VISION_LIBS_XTENSA_PIE_MORPHOLOGY)
void evl_s3_gray3_erode_blocks(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                               uint8_t *out, size_t blocks, uint32_t limit);
void evl_s3_gray3_dilate_blocks(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                                uint8_t *out, size_t blocks, uint32_t limit);
#endif
#if defined(ESP_VISION_LIBS_XTENSA_PIE_MEDIAN)
void evl_s3_gray3_median_blocks(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                                uint8_t *out, size_t blocks);
#endif

evl_pie_gray3_span_t evl_s3_gray3_row(
    filter_op_t op, int cutoff, const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
    uint8_t *out, size_t width, size_t begin, size_t end)
{
    const evl_pie_gray3_span_t fallback = {0};
    if (width < 48 || (((uintptr_t)top | (uintptr_t)center | (uintptr_t)bottom | (uintptr_t)out) & 15)) {
        return fallback;
    }
    const size_t first = begin < 16 ? 16 : (begin + 15) & ~(size_t)15;
    const size_t readable_end = (width & ~(size_t)15) - 16;
    const size_t aligned_end = end & ~(size_t)15;
    const size_t last = aligned_end < readable_end ? aligned_end : readable_end;
    if (first >= last) {
        return fallback;
    }
    const size_t preceding = first - 16;
    const size_t blocks = (last - first) / 16;
    switch (op) {
#if defined(ESP_VISION_LIBS_XTENSA_PIE_MORPHOLOGY)
    case FILTER_ERODE:
    case FILTER_DILATE: {
        if (cutoff < 0 || cutoff > 9 || !evl_xtensa_pie_task_allowed()) {
            return fallback;
        }
        // The vector counts zero pixels with negative values in [-9, 0].
        const bool erode = op == FILTER_ERODE;
        const uint32_t limit = (uint8_t)(erode ? -cutoff : cutoff - 9) * UINT32_C(0x01010101);
        if (erode) {
            evl_s3_gray3_erode_blocks(top + preceding, center + preceding, bottom + preceding, out + first, blocks, limit);
        } else {
            evl_s3_gray3_dilate_blocks(top + preceding, center + preceding, bottom + preceding, out + first, blocks, limit);
        }
        break;
    }
#endif
#if defined(ESP_VISION_LIBS_XTENSA_PIE_MEDIAN)
    case FILTER_MEDIAN:
        if (cutoff != 4 || !evl_xtensa_pie_task_allowed()) {
            return fallback;
        }
        evl_s3_gray3_median_blocks(top + preceding, center + preceding, bottom + preceding, out + first, blocks);
        break;
#endif
    default:
        return fallback;
    }
    return (evl_pie_gray3_span_t) {
        first, last
    };
}
