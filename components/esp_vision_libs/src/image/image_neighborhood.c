/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"
#if defined(ESP_PLATFORM)
#include "sdkconfig.h"
#endif
#include "image_mean_workspace.h"
#include "validation_image.h"

#include <string.h>

typedef struct {
    filter_op_t op;
    int cutoff;
    int offset;
    bool threshold;
    bool invert;
    bool rgb565;
    const uint8_t *midpoint_bias;
    const esp_vision_libs_image_view_t *mask;
} gray3_filter_t;

#define MIN_VALUE(i, j) (values[i] < values[j] ? values[i] : values[j])
#define MAX_VALUE(i, j) (values[i] > values[j] ? values[i] : values[j])
#define SORT_PAIR(i, j) do { \
        const uint8_t a = values[i], b = values[j]; \
        values[i] = a < b ? a : b; \
        values[j] = a > b ? a : b; \
    } while (0)

// For percentile 0.5 imlib requests the fourth value of nine. Omit the
// comparators and outputs that cannot reach that rank in the full network.
static inline unsigned gray3_fourth(uint8_t *values)
{
    SORT_PAIR(0, 3);
    SORT_PAIR(1, 7);
    SORT_PAIR(2, 5);
    SORT_PAIR(4, 8);
    SORT_PAIR(0, 7);
    SORT_PAIR(2, 4);
    SORT_PAIR(3, 8);
    SORT_PAIR(5, 6);
    values[2] = MAX_VALUE(0, 2);
    SORT_PAIR(1, 3);
    SORT_PAIR(4, 5);
    values[7] = MIN_VALUE(7, 8);
    values[4] = MAX_VALUE(1, 4);
    values[3] = MIN_VALUE(3, 6);
    values[5] = MIN_VALUE(5, 7);
    SORT_PAIR(2, 4);
    SORT_PAIR(3, 5);
    values[3] = MAX_VALUE(2, 3);
    values[4] = MIN_VALUE(4, 5);
    return MIN_VALUE(3, 4) & 0xfc;
}

static unsigned gray3_percentile(uint8_t *values, int cutoff)
{
    // This network sorts all nine values for the other supported ranks.
    SORT_PAIR(0, 3);
    SORT_PAIR(1, 7);
    SORT_PAIR(2, 5);
    SORT_PAIR(4, 8);
    SORT_PAIR(0, 7);
    SORT_PAIR(2, 4);
    SORT_PAIR(3, 8);
    SORT_PAIR(5, 6);
    SORT_PAIR(0, 2);
    SORT_PAIR(1, 3);
    SORT_PAIR(4, 5);
    SORT_PAIR(7, 8);
    SORT_PAIR(1, 4);
    SORT_PAIR(3, 6);
    SORT_PAIR(5, 7);
    SORT_PAIR(0, 1);
    SORT_PAIR(2, 4);
    SORT_PAIR(3, 5);
    SORT_PAIR(6, 8);
    SORT_PAIR(2, 3);
    SORT_PAIR(4, 5);
    SORT_PAIR(6, 7);
    SORT_PAIR(1, 2);
    SORT_PAIR(3, 4);
    SORT_PAIR(5, 6);
    return values[cutoff - 1] & 0xfc;
}

#undef MIN_VALUE
#undef MAX_VALUE
#undef SORT_PAIR

static inline unsigned gray3_column(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                                    size_t x, bool morphology)
{
    if (morphology) {
        return (top[x] != 0) + (center[x] != 0) + (bottom[x] != 0);
    }
    return top[x] + center[x] + bottom[x];
}

static inline uint8_t gray3_threshold(int value, unsigned original, gray3_filter_t filter)
{
    return filter.threshold ? (((value - filter.offset < (int)original) ^ filter.invert) ? 255 : 0) : value;
}

static void gray3_mode_row(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                           uint8_t *out, size_t width, size_t begin, size_t end, size_t y, bool interior,
                           gray3_filter_t filter)
{
    const uint8_t *rows[] = {top, center, bottom};
    uint8_t bins[256];
    int mode = 0, count = 0;
    // Only the unmasked tie depends on the preceding window outside the ROI.
    for (size_t x = filter.mask ? begin : 0; x < end; ++x) {
        if (filter.mask && !evl_image_mask_pixel(filter.mask, x, y)) {
            out[x] = center[x];
            continue;
        }
        if (!filter.mask && interior && x > 1 && x + 1 < width) {
            for (size_t j = 0; j < 3; ++j) {
                const int removed = rows[j][x - 2], added = rows[j][x + 1];
                const int remaining = --bins[removed];
                if (removed == mode) {
                    count = remaining < 4 ? 256 : remaining;
                }
                const int increased = ++bins[added];
                if (increased > count) {
                    count = increased;
                    mode = added;
                }
            }
            if (count == 256) {
                count = 0;
                // Only nine pixels can have nonzero counts. Match the original
                // histogram scan's preference for the smaller value on a tie.
                for (size_t j = 0; j < 3; ++j) {
                    for (size_t i = x - 1; i <= x + 1; ++i) {
                        const int pixel = rows[j][i], frequency = bins[pixel];
                        if (frequency > count || (frequency == count && pixel < mode)) {
                            mode = pixel;
                            count = frequency;
                        }
                    }
                }
            }
        } else {
            const size_t columns[] = {x ? x - 1 : x, x, x + (x + 1 < width)};
            memset(bins, 0, sizeof(bins));
            count = 0;
            for (size_t j = 0; j < 3; ++j) {
                for (size_t i = 0; i < 3; ++i) {
                    const int pixel = rows[j][columns[i]], frequency = ++bins[pixel];
                    if (frequency > count) {
                        mode = pixel;
                        count = frequency;
                    }
                }
            }
        }
        if (x >= begin) {
            out[x] = gray3_threshold(mode, center[x], filter);
        }
    }
}

static inline void gray3_midpoint_sample(int pixel, int *low, int *high)
{
    /* The legacy scan considers a pixel for max only if it does not set a
     * new min. Preserve the order of all nine samples. */
    const int candidate = pixel & -(pixel >= *low);
    *low = pixel < *low ? pixel : *low;
    *high = candidate > *high ? candidate : *high;
}

static inline uint8_t gray3_midpoint_pixel(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                                           size_t left, size_t x, size_t right, gray3_filter_t filter)
{
    int low = 255, high = 0;
    gray3_midpoint_sample(top[left], &low, &high);
    gray3_midpoint_sample(top[x], &low, &high);
    gray3_midpoint_sample(top[right], &low, &high);
    gray3_midpoint_sample(center[left], &low, &high);
    const unsigned original = center[x];
    gray3_midpoint_sample(original, &low, &high);
    gray3_midpoint_sample(center[right], &low, &high);
    gray3_midpoint_sample(bottom[left], &low, &high);
    gray3_midpoint_sample(bottom[x], &low, &high);
    gray3_midpoint_sample(bottom[right], &low, &high);
    /* Strictly descending windows used to index before the bias table. */
    const int span = high >= low ? high - low : 0;
    return gray3_threshold(low + filter.midpoint_bias[span], original, filter);
}

static void gray3_row_c(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                        uint8_t *out, size_t width, size_t begin, size_t end, gray3_filter_t filter)
{
    if (filter.op == FILTER_MEDIAN) {
        // A zero rank returns the legacy sentinel (uint8_t)-1 << 2.
        if (!filter.cutoff) {
            if (!filter.threshold) {
                memset(out + begin, 252, end - begin);
            } else {
                for (size_t x = begin; x < end; ++x) {
                    out[x] = gray3_threshold(252, center[x], filter);
                }
            }
            return;
        }
        for (size_t x = begin; x < end; ++x) {
            const size_t left = x ? x - 1 : x, right = x + (x + 1 < width);
            uint8_t values[] = {top[left], top[x], top[right], center[left], center[x], center[right],
                                bottom[left], bottom[x], bottom[right]
                               };
            const unsigned value = filter.cutoff == 4 ? gray3_fourth(values) : gray3_percentile(values, filter.cutoff);
            out[x] = gray3_threshold(value, center[x], filter);
        }
        return;
    }
    if (filter.op == FILTER_MIDPOINT) {
        if (!begin) {
            out[0] = gray3_midpoint_pixel(top, center, bottom, 0, 0, width > 1, filter);
            begin = 1;
        }
        const size_t last = width - 1;
        const size_t interior_end = end < width ? end : last;
        for (size_t x = begin; x < interior_end; ++x) {
            out[x] = gray3_midpoint_pixel(top, center, bottom, x - 1, x, x + 1, filter);
        }
        if (end == width && begin < end) {
            out[last] = gray3_midpoint_pixel(top, center, bottom, last - 1, last, last, filter);
        }
        return;
    }
    const bool erode = filter.op == FILTER_ERODE, dilate = filter.op == FILTER_DILATE;
    const bool edges = filter.op == FILTER_EDGES;
    const bool morphology = erode || dilate;
    unsigned left = gray3_column(top, center, bottom, begin ? begin - 1 : begin, morphology);
    unsigned middle = gray3_column(top, center, bottom, begin, morphology);
    if (filter.op == FILTER_MEAN && !filter.threshold) {
        // Reuse each vertical sum for three outputs. Leave the last pixel
        // to the common loop so the right border is replicated exactly once.
        const unsigned multiplier = 65536 / 9;
        for (; end - begin > 3; begin += 3) {
            const unsigned a = gray3_column(top, center, bottom, begin + 1, false);
            const unsigned b = gray3_column(top, center, bottom, begin + 2, false);
            const unsigned c = gray3_column(top, center, bottom, begin + 3, false);
            out[begin] = ((left + middle + a) * multiplier) >> 16;
            out[begin + 1] = ((middle + a + b) * multiplier) >> 16;
            out[begin + 2] = ((a + b + c) * multiplier) >> 16;
            left = b;
            middle = c;
        }
    }
    for (size_t x = begin; x < end; ++x) {
        const unsigned right = gray3_column(top, center, bottom, x + (x + 1 < width), morphology);
        const int sum = left + middle + right;
        const unsigned original = center[x];
        int value;
        if (erode) {
            value = sum < 9 - filter.cutoff ? 0 : original;
        } else if (dilate) {
            value = sum > filter.cutoff ? 255 : original;
        } else if (edges) {
            // Simple edges threshold a saturated 3x3 high-pass result.
            const int response = (int)original * 9 - sum;
            const int clamped = response < 0 ? 0 : response > 255 ? 255 : response;
            value = filter.offset <= clamped && clamped <= filter.cutoff ? 255 : 0;
        } else {
            value = (sum * (65536 / 9)) >> 16;
        }
        out[x] = gray3_threshold(value, original, filter);
        left = middle;
        middle = right;
    }
}

static void gray3_row(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                      uint8_t *out, size_t width, size_t begin, size_t end, gray3_filter_t filter)
{
#if defined(ESP_VISION_LIBS_RISCV_PIE_MEDIAN) || defined(ESP_VISION_LIBS_RISCV_PIE_MORPHOLOGY) || \
    defined(ESP_VISION_LIBS_XTENSA_PIE_MEDIAN) || defined(ESP_VISION_LIBS_XTENSA_PIE_MORPHOLOGY)
    if (!filter.threshold) {
#if defined(ESP_VISION_LIBS_XTENSA_PIE_MEDIAN) || defined(ESP_VISION_LIBS_XTENSA_PIE_MORPHOLOGY)
        const evl_pie_gray3_span_t span = evl_s3_gray3_row(filter.op, filter.cutoff, top, center, bottom,
                                                           out, width, begin, end);
#else
        const evl_pie_gray3_span_t span = evl_pie_gray3_row(filter.op, filter.cutoff, top, center, bottom,
                                                            out, width, begin, end);
#endif
        if (span.end) {
            if (begin < span.begin) {
                gray3_row_c(top, center, bottom, out, width, begin, span.begin, filter);
            }
            if (span.end < end) {
                gray3_row_c(top, center, bottom, out, width, span.end, end, filter);
            }
            return;
        }
    }
#endif
    gray3_row_c(top, center, bottom, out, width, begin, end, filter);
}

static inline unsigned neighborhood_rgb565_read(const uint8_t *row, size_t x)
{
    return row[x * 2] | ((unsigned)row[x * 2 + 1] << 8);
}

static inline void neighborhood_rgb565_write(uint8_t *row, size_t x, unsigned value)
{
    row[x * 2] = value;
    row[x * 2 + 1] = value >> 8;
}

static inline uint32_t rgb565_mean_lanes(unsigned pixel)
{
    // Ten bits per channel hold a sum of nine samples without cross-lane carries.
    return ((uint32_t)(pixel & 0xf800u) << 9) | ((uint32_t)(pixel & 0x07e0u) << 5) | (pixel & 31u);
}

static inline uint32_t rgb565_mean_column(const uint8_t *top, const uint8_t *center,
                                          const uint8_t *bottom, size_t x)
{
    return rgb565_mean_lanes(neighborhood_rgb565_read(top, x)) +
           rgb565_mean_lanes(neighborhood_rgb565_read(center, x)) +
           rgb565_mean_lanes(neighborhood_rgb565_read(bottom, x));
}

static inline int rgb565_mean_luma(unsigned pixel)
{
    const unsigned r = pixel >> 11, g = (pixel >> 5) & 63u, b = pixel & 31u;
    return (38u * ((r << 3) | (r >> 2)) + 75u * ((g << 2) | (g >> 4)) +
            15u * ((b << 3) | (b >> 2))) >> 7;
}

static void rgb565_mean_row(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                            uint8_t *out, size_t width, size_t begin, size_t end, gray3_filter_t filter)
{
    const uint32_t reciprocal = 65536u / 9;
    uint32_t left = rgb565_mean_column(top, center, bottom, begin ? begin - 1 : begin);
    uint32_t middle = rgb565_mean_column(top, center, bottom, begin);
    for (size_t x = begin; x < end; ++x) {
        const uint32_t right = rgb565_mean_column(top, center, bottom, x + (x + 1 < width));
        const uint32_t sum = left + middle + right;
        // Preserve the legacy fixed-point rounding, including exact multiples of nine.
        const unsigned r = ((sum >> 20) * reciprocal) >> 16;
        const unsigned g = (((sum >> 10) & 1023u) * reciprocal) >> 16;
        const unsigned b = ((sum & 1023u) * reciprocal) >> 16;
        unsigned result = (r << 11) | (g << 5) | b;
        if (filter.threshold) {
            const int original = rgb565_mean_luma(neighborhood_rgb565_read(center, x));
            result = ((rgb565_mean_luma(result) - filter.offset < original) ^ filter.invert) ? UINT16_MAX : 0;
        }
        neighborhood_rgb565_write(out, x, result);
        left = middle;
        middle = right;
    }
}

static inline unsigned rgb565_nonzero_column(const uint8_t *top, const uint8_t *center,
                                             const uint8_t *bottom, size_t x)
{
    return (neighborhood_rgb565_read(top, x) != 0) + (neighborhood_rgb565_read(center, x) != 0) +
           (neighborhood_rgb565_read(bottom, x) != 0);
}

static void rgb565_morph_row(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                             uint8_t *out, size_t width, size_t begin, size_t end, gray3_filter_t filter)
{
    const bool erode = filter.op == FILTER_ERODE;
    unsigned left = rgb565_nonzero_column(top, center, bottom, begin ? begin - 1 : begin);
    unsigned middle = rgb565_nonzero_column(top, center, bottom, begin);
    for (size_t x = begin; x < end; ++x) {
        const unsigned right = rgb565_nonzero_column(top, center, bottom, x + (x + 1 < width));
        const int sum = left + middle + right;
        unsigned result = neighborhood_rgb565_read(center, x);
        if (erode ? sum < 9 - filter.cutoff : sum > filter.cutoff) {
            result = erode ? 0 : UINT16_MAX;
        }
        neighborhood_rgb565_write(out, x, result);
        left = middle;
        middle = right;
    }
}

static void gray3_native_span(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                              uint8_t *out, size_t width, size_t begin, size_t end, gray3_filter_t filter)
{
    if (filter.rgb565) {
        if (filter.op == FILTER_MEAN) {
            rgb565_mean_row(top, center, bottom, out, width, begin, end, filter);
            return;
        }
#if defined(ESP_VISION_LIBS_RISCV_PIE_MORPHOLOGY)
        if (end - begin >= 8) {
            const evl_pie_gray3_span_t span = evl_pie_rgb565_morph_row(filter.op, filter.cutoff, top, center, bottom,
                                                                       out, width, begin, end);
            if (span.end) {
                if (begin < span.begin) {
                    rgb565_morph_row(top, center, bottom, out, width, begin, span.begin, filter);
                }
                if (span.end < end) {
                    rgb565_morph_row(top, center, bottom, out, width, span.end, end, filter);
                }
                return;
            }
        }
#endif
        rgb565_morph_row(top, center, bottom, out, width, begin, end, filter);
    } else {
        gray3_row(top, center, bottom, out, width, begin, end, filter);
    }
}

static void gray3_masked_row(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                             uint8_t *out, size_t width, size_t begin, size_t end, size_t y,
                             gray3_filter_t filter)
{
    if (!filter.mask) {
        gray3_native_span(top, center, bottom, out, width, begin, end, filter);
        return;
    }
#if defined(CONFIG_IDF_TARGET_ESP32S31)
    // GRAY8 masks select pixels by their high bit. Scan the row once and
    // copy excluded pixels directly, including single-pixel gaps.
    if (!filter.rgb565 && filter.mask->format == ESP_VISION_LIBS_GRAY8) {
        const uint8_t *mask = (const uint8_t *)filter.mask->data + y * filter.mask->stride_bytes;
        while (begin < end) {
            if (mask[begin] < 128) {
                out[begin] = center[begin];
                ++begin;
                continue;
            }
            size_t stop = begin + 1;
            while (stop < end && mask[stop] >= 128) {
                ++stop;
            }
            if (stop - begin < 16) {
                gray3_row_c(top, center, bottom, out, width, begin, stop, filter);
            } else {
                gray3_row(top, center, bottom, out, width, begin, stop, filter);
            }
            begin = stop;
        }
        return;
    }
#endif
    const size_t bytes = filter.rgb565 ? 2 : 1;
    while (begin < end) {
        if (!evl_image_mask_pixel(filter.mask, begin, y)) {
            memcpy(out + begin * bytes, center + begin * bytes, bytes);
            ++begin;
            continue;
        }
        size_t stop = begin + 1;
        while (stop < end && evl_image_mask_pixel(filter.mask, stop, y)) {
            ++stop;
        }
#if defined(ESP_VISION_LIBS_XTENSA_PIE_MEDIAN) || defined(ESP_VISION_LIBS_XTENSA_PIE_MORPHOLOGY) || \
    (defined(CONFIG_IDF_TARGET_ESP32S31) && (defined(ESP_VISION_LIBS_RISCV_PIE_MEDIAN) || defined(ESP_VISION_LIBS_RISCV_PIE_MORPHOLOGY)))
        // A fragmented mask can produce thousands of one-pixel runs. None
        // shorter than one GRAY8 vector can enter the S3 or S31 row kernel.
        if (!filter.rgb565 && stop - begin < 16) {
            gray3_row_c(top, center, bottom, out, width, begin, stop, filter);
            begin = stop;
            continue;
        }
#endif
        gray3_native_span(top, center, bottom, out, width, begin, stop, filter);
        begin = stop;
    }
}

static inline uint32_t gray1_load(const uint8_t *row, size_t word)
{
    const uint8_t *p = row + word * 4;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    uint32_t value;
    memcpy(&value, p, sizeof(value));
    return value;
#else
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
#endif
}

static inline void gray1_store(uint8_t *row, size_t word, uint32_t value)
{
    uint8_t *p = row + word * 4;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    memcpy(p, &value, sizeof(value));
#else
    p[0] = value;
    p[1] = value >> 8;
    p[2] = value >> 16;
    p[3] = value >> 24;
#endif
}

static inline uint32_t gray1_low_bits(size_t bits)
{
    return bits == 32 ? UINT32_MAX : (UINT32_C(1) << bits) - 1;
}

typedef struct {
    uint32_t left, center, right;
} gray1_span_t;

static inline gray1_span_t gray1_span(const uint8_t *row, uint32_t center, size_t word,
                                      size_t words, size_t last_bit)
{
    const uint32_t left = (center << 1) | (word ? gray1_load(row, word - 1) >> 31 : center & 1);
    uint32_t right = center >> 1;
    if (word + 1 < words) {
        right |= gray1_load(row, word + 1) << 31;
    } else {
        // Replicate the last visible bit without admitting padding from the source word.
        const uint32_t edge = UINT32_C(1) << last_bit;
        right = (right & ~edge) | (center & edge);
    }
    return (gray1_span_t) {
        left, center, right
    };
}

static inline uint32_t gray1_add_three(uint32_t a, uint32_t b, uint32_t c, uint32_t *carry)
{
    const uint32_t different = a ^ b;
    *carry = (a & b) | (different & c);
    return different ^ c;
}

static uint32_t gray1_count_at_least(gray1_span_t top, gray1_span_t middle, gray1_span_t bottom,
                                     unsigned minimum)
{
    if (minimum == 9) {
        return top.left & top.center & top.right & middle.left & middle.center & middle.right &
               bottom.left & bottom.center & bottom.right;
    }
    if (minimum == 1) {
        return top.left | top.center | top.right | middle.left | middle.center | middle.right |
               bottom.left | bottom.center | bottom.right;
    }

    // Each 32-bit plane contains one bit of the independent count for 32 pixels.
    uint32_t top_high, middle_high, bottom_high, carry_one, carry_two;
    const uint32_t top_low = gray1_add_three(top.left, top.center, top.right, &top_high);
    const uint32_t middle_low = gray1_add_three(middle.left, middle.center, middle.right, &middle_high);
    const uint32_t bottom_low = gray1_add_three(bottom.left, bottom.center, bottom.right, &bottom_high);
    const uint32_t ones = gray1_add_three(top_low, middle_low, bottom_low, &carry_one);
    const uint32_t high_low = gray1_add_three(top_high, middle_high, bottom_high, &carry_two);
    const uint32_t twos = high_low ^ carry_one;
    const uint32_t carry_four = high_low & carry_one;
    const uint32_t fours = carry_two ^ carry_four;
    const uint32_t eights = carry_two & carry_four;

    // With equal higher bits, each step carries the result of the lower-bit comparison.
    uint32_t pass = minimum & 1 ? ones : UINT32_MAX;
    pass = minimum & 2 ? twos & pass : twos | pass;
    pass = minimum & 4 ? fours & pass : fours | pass;
    pass = minimum & 8 ? eights & pass : eights | pass;
    return pass;
}

static inline uint32_t gray1_threshold(uint32_t filtered, uint32_t original, int offset, bool invert)
{
    // imlib compares against a uint32_t original bit. Only unsigned zero is less than one.
    const uint32_t result = offset == 0 ? original & ~filtered : offset == 1 ? original & filtered : 0;
    return invert ? ~result : result;
}

static uint32_t gray1_mask_word(const esp_vision_libs_image_view_t *mask, size_t y, size_t word,
                                size_t begin, size_t end)
{
    if (!mask) {
        return UINT32_MAX;
    }
    if (mask->format == ESP_VISION_LIBS_GRAY1) {
        const uint8_t *row = (const uint8_t *)mask->data + y * mask->stride_bytes;
        return gray1_load(row, word);
    }
    const size_t x = word * 32;
    const size_t first = begin > x ? begin : x;
    const size_t last = end < x + 32 ? end : x + 32;
    uint32_t selected = 0;
    for (size_t i = first; i < last; ++i) {
        selected |= (uint32_t)evl_image_mask_pixel(mask, i, y) << (i - x);
    }
    return selected;
}

static void gray1_row(const uint8_t *top, const uint8_t *center, const uint8_t *bottom, const uint8_t *input,
                      uint8_t *out, size_t width, size_t begin, size_t end, size_t y, gray3_filter_t filter,
                      bool hat, bool preserve_padding)
{
    const size_t words = (width + 31) / 32;
    const size_t last_bit = (width - 1) % 32;
    const uint32_t tail = gray1_low_bits(last_bit + 1);
    const bool erode = filter.op == FILTER_ERODE, dilate = filter.op == FILTER_DILATE;
    const unsigned minimum = erode ? 9 - filter.cutoff : dilate ? filter.cutoff + 1 : filter.cutoff;
    for (size_t word = 0; word < words; ++word) {
        const size_t x = word * 32;
        const uint32_t original = gray1_load(input, word);
        uint32_t result = original;
        uint32_t selected = 0;
        if (begin < end && begin < x + 32 && end > x) {
            selected = gray1_low_bits(end - x < 32 ? end - x : 32) &
                       ~gray1_low_bits(begin > x ? begin - x : 0) &
                       gray1_mask_word(filter.mask, y, word, begin, end);
        }
        if (selected) {
            const uint32_t center_word = input == center ? original : gray1_load(center, word);
            uint32_t filtered;
            if (!minimum) {
                filtered = UINT32_MAX;
            } else if (minimum > 9) {
                filtered = 0;
            } else {
                const gray1_span_t a = gray1_span(top, gray1_load(top, word), word, words, last_bit);
                const gray1_span_t b = gray1_span(center, center_word, word, words, last_bit);
                const gray1_span_t c = gray1_span(bottom, gray1_load(bottom, word), word, words, last_bit);
                filtered = gray1_count_at_least(a, b, c, minimum);
            }
            if (erode) {
                filtered &= center_word;
            } else if (dilate) {
                filtered |= center_word;
            } else if (filter.threshold) {
                filtered = gray1_threshold(filtered, original, filter.offset, filter.invert);
            }
            if (hat) {
                filtered ^= original;
            }
            result = (original & ~selected) | (filtered & selected);
        }
        if (preserve_padding && word + 1 == words && tail != UINT32_MAX) {
            result = (result & tail) | (gray1_load(out, word) & ~tail);
        }
        gray1_store(out, word, result);
    }
}

static void gray3_filter(const esp_vision_libs_image_view_t *source, const esp_vision_libs_rect_t *roi,
                         gray3_filter_t filter, uint8_t *scratch, esp_vision_libs_image_buffer_t *destination)
{
    const size_t width = source->width;
    const bool packed = source->format == ESP_VISION_LIBS_GRAY1;
    const size_t pixel_bytes = filter.rgb565 ? 2 : 1;
    const size_t row_bytes = evl_image_row_bytes(source->width, source->format);
    const size_t x0 = roi ? (size_t)roi->x : 0, y0 = roi ? (size_t)roi->y : 0;
    const size_t x1 = roi ? x0 + (size_t)roi->width : width;
    const size_t y1 = roi ? y0 + (size_t)roi->height : source->height;
    const uint8_t *pixels = source->data;
    uint8_t *output = destination->data;
    const bool in_place = pixels == output;
    // The previous RGB565 backend wrote only the ROI into a separate destination.
    const bool output_roi_only = !in_place && roi && filter.rgb565 && filter.op == FILTER_MEAN;
    uint64_t last_yield = evl_port_now_us();
    for (size_t y = 0; y < source->height; ++y) {
        if (output_roi_only && (y < y0 || y >= y1)) {
            continue;
        }
        const uint8_t *center = pixels + y * source->stride_bytes;
        const uint8_t *top = y ? center - source->stride_bytes : center;
        const uint8_t *bottom = y + 1 < source->height ? center + source->stride_bytes : center;
        uint8_t *row = in_place ? scratch + (y & 1) * row_bytes : output + y * destination->stride_bytes;
        if (packed) {
            gray1_row(top, center, bottom, center, row, width, x0, y >= y0 && y < y1 ? x1 : x0, y,
                      filter, false, !in_place);
        } else if (y >= y0 && y < y1) {
            if (!output_roi_only) {
                memcpy(row, center, x0 * pixel_bytes);
            }
            if (filter.op == FILTER_MODE) {
                gray3_mode_row(top, center, bottom, row, width, x0, x1, y, y > 0 && y + 1 < source->height, filter);
            } else {
                gray3_masked_row(top, center, bottom, row, width, x0, x1, y, filter);
            }
            if (!output_roi_only) {
                memcpy(row + x1 * pixel_bytes, center + x1 * pixel_bytes, (width - x1) * pixel_bytes);
            }
        } else {
            memcpy(row, center, row_bytes);
        }
        // Delay each in-place write until the next row is no longer using its source.
        if (in_place && y) {
            memcpy(output + (y - 1) * destination->stride_bytes, scratch + ((y - 1) & 1) * row_bytes, row_bytes);
        }
        const uint64_t now = evl_port_now_us();
        if (now - last_yield >= UINT64_C(10000)) {
            evl_port_yield();
            last_yield = evl_port_now_us();
        }
    }
    if (in_place) {
        const size_t last = source->height - 1;
        memcpy(output + last * destination->stride_bytes, scratch + (last & 1) * row_bytes, row_bytes);
    }
}

static void gray3_first_stage_row(const esp_vision_libs_image_view_t *source, size_t y,
                                  uint8_t *row, gray3_filter_t filter)
{
    const uint8_t *center = (const uint8_t *)source->data + y * source->stride_bytes;
    const uint8_t *top = y ? center - source->stride_bytes : center;
    const uint8_t *bottom = y + 1 < source->height ? center + source->stride_bytes : center;
    if (source->format == ESP_VISION_LIBS_GRAY1) {
        gray1_row(top, center, bottom, center, row, source->width, 0, source->width, y, filter, false, false);
    } else {
        gray3_masked_row(top, center, bottom, row, source->width, 0, source->width, y, filter);
    }
}

static inline unsigned channel_difference(unsigned a, unsigned b)
{
    return a > b ? a - b : b - a;
}

static inline unsigned rgb565_difference(unsigned a, unsigned b)
{
    return (channel_difference(a >> 11, b >> 11) << 11) |
           (channel_difference((a >> 5) & 63, (b >> 5) & 63) << 5) |
           channel_difference(a & 31, b & 31);
}

static void gray3_compound_filter(const esp_vision_libs_image_view_t *source, const esp_vision_libs_rect_t *roi,
                                  gray3_filter_t filter, uint8_t *scratch,
                                  esp_vision_libs_image_buffer_t *destination)
{
    const size_t width = source->width, height = source->height;
    const bool packed = source->format == ESP_VISION_LIBS_GRAY1;
    const size_t pixel_bytes = filter.rgb565 ? 2 : 1;
    const size_t row_bytes = evl_image_row_bytes(source->width, source->format);
    const size_t x0 = roi ? (size_t)roi->x : 0, y0 = roi ? (size_t)roi->y : 0;
    const size_t x1 = roi ? x0 + (size_t)roi->width : width;
    const size_t y1 = roi ? y0 + (size_t)roi->height : height;
    const bool hat = filter.op == FILTER_TOP_HAT || filter.op == FILTER_BLACK_HAT;
    const bool opening = filter.op == FILTER_OPEN || filter.op == FILTER_TOP_HAT;
    const bool in_place = source->data == destination->data;
    gray3_filter_t first = filter, second = filter;
    first.op = opening ? FILTER_ERODE : FILTER_DILATE;
    second.op = opening ? FILTER_DILATE : FILTER_ERODE;
    if (filter.op == FILTER_EDGES) {
        first = filter;
        second.cutoff = 2;
    }
    uint8_t *prior = scratch, *current = scratch + row_bytes, *next = scratch + 2 * row_bytes;
    uint64_t last_yield = evl_port_now_us();
    const size_t start = y0 ? y0 - 1 : 0;
    gray3_first_stage_row(source, start, y0 ? prior : current, first);
    if (y0) {
        gray3_first_stage_row(source, y0, current, first);
    }
    for (size_t y = 0; y < height; ++y) {
        const uint8_t *input = (const uint8_t *)source->data + y * source->stride_bytes;
        uint8_t *out = (uint8_t *)destination->data + y * destination->stride_bytes;
        if (y >= y0 && y < y1) {
            // The next intermediate row is the last one to read input row y.
            if (y + 1 < height) {
                gray3_first_stage_row(source, y + 1, next, first);
            }
            const uint8_t *top = y ? prior : current;
            const uint8_t *bottom = y + 1 < height ? next : current;
            if (packed) {
                gray1_row(top, current, bottom, input, out, width, x0, x1, y, second, hat, true);
            } else {
                uint8_t *row = hat ? scratch + 3 * row_bytes : out;
                gray3_masked_row(top, current, bottom, row, width, x0, x1, y, second);
                bool generic_hat = hat;
#if defined(CONFIG_IDF_TARGET_ESP32S31)
                // Keep the common grayscale difference loop free of per-pixel
                // format checks and generic mask lookups.
                if (hat && !filter.rgb565 && (!filter.mask || filter.mask->format == ESP_VISION_LIBS_GRAY8)) {
                    const uint8_t *mask = filter.mask ?
                                          (const uint8_t *)filter.mask->data + y * filter.mask->stride_bytes : NULL;
                    for (size_t x = x0; x < x1; ++x) {
                        out[x] = !mask || mask[x] >= 128 ? channel_difference(input[x], row[x]) : input[x];
                    }
                    generic_hat = false;
                }
#endif
                if (generic_hat) {
                    for (size_t x = x0; x < x1; ++x) {
                        const bool selected = !filter.mask || evl_image_mask_pixel(filter.mask, x, y);
                        if (filter.rgb565) {
                            const unsigned original = neighborhood_rgb565_read(input, x);
                            const unsigned result = selected ? rgb565_difference(original, neighborhood_rgb565_read(row, x)) : original;
                            neighborhood_rgb565_write(out, x, result);
                        } else {
                            out[x] = selected ? channel_difference(input[x], row[x]) : input[x];
                        }
                    }
                }
                if (!in_place) {
                    memcpy(out, input, x0 * pixel_bytes);
                    memcpy(out + x1 * pixel_bytes, input + x1 * pixel_bytes, (width - x1) * pixel_bytes);
                }
            }
            uint8_t *reuse = prior;
            prior = current;
            current = next;
            next = reuse;
        } else if (!in_place && packed) {
            gray1_row(input, input, input, input, out, width, 0, 0, y, second, false, true);
        } else if (!in_place) {
            memcpy(out, input, row_bytes);
        }
        const uint64_t now = evl_port_now_us();
        if (now - last_yield >= UINT64_C(10000)) {
            evl_port_yield();
            last_yield = evl_port_now_us();
        }
    }
}

esp_vision_libs_status_t esp_vision_libs_image_gray3_workspace(
    const esp_vision_libs_image_view_t *source, size_t *workspace)
{
    if (!evl_api_image(source) || !evl_api_array(workspace, 1, sizeof(*workspace)) ||
            evl_api_overlap(workspace, sizeof(*workspace), source, sizeof(*source)) ||
            evl_api_overlap(workspace, sizeof(*workspace), source->data, source->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (source->format != ESP_VISION_LIBS_GRAY8) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    *workspace = (size_t)source->width * 2;
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_libs_image_rgb565_mean3_workspace(
    const esp_vision_libs_image_view_t *source, size_t *workspace_bytes)
{
    if (!evl_api_image(source) || !evl_api_array(workspace_bytes, 1, sizeof(*workspace_bytes)) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), source, sizeof(*source)) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), source->data, source->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (source->format != ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    return evl_rgb565_mean_workspace(source->width, workspace_bytes) ? ESP_VISION_LIBS_OK : ESP_VISION_LIBS_INVALID_ARGUMENT;
}

esp_vision_libs_status_t evl_image_gray3_filter_run(
    esp_vision_libs_context_t context, filter_op_t op, const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi, const void *config, size_t config_size,
    esp_vision_libs_image_buffer_t *destination)
{
    const bool morphology = op >= FILTER_ERODE && op <= FILTER_BLACK_HAT;
    const bool packed = source->format == ESP_VISION_LIBS_GRAY1 &&
                        (morphology || op == FILTER_MEDIAN || op == FILTER_MODE || op == FILTER_MIDPOINT);
    const bool rgb565 = (morphology || op == FILTER_MEAN) && source->format == ESP_VISION_LIBS_RGB565_LE;
    if (source->format != ESP_VISION_LIBS_GRAY8 && !packed && !rgb565) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    gray3_filter_t filter = {.op = op, .rgb565 = rgb565};
    uint8_t midpoint_bias[256];
    const bool compound = (op >= FILTER_OPEN && op <= FILTER_BLACK_HAT) || op == FILTER_EDGES;
    if (op == FILTER_EDGES) {
        const esp_vision_libs_edges_config_t *e = config;
        filter.offset = e->low_threshold;
        filter.cutoff = e->high_threshold;
    } else if (morphology) {
        const esp_vision_libs_morphology_config_t *m = config;
        if (m->radius != 1) {
            return ESP_VISION_LIBS_UNSUPPORTED;
        }
        filter.mask = m->mask;
        filter.cutoff = m->threshold;
    } else {
        const esp_vision_libs_filter_config_t *common = config;
        if (common->radius != 1) {
            return ESP_VISION_LIBS_UNSUPPORTED;
        }
        if (common->offset < INT32_MIN + 255 || common->offset > INT32_MAX - 255) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        filter.threshold = common->threshold;
        filter.invert = common->invert;
        filter.offset = common->offset;
        filter.mask = common->mask;
        if (op == FILTER_MEDIAN) {
            const esp_vision_libs_median_config_t *m = config;
            filter.cutoff = (int)(m->percentile * 9.0f);
        } else if (op == FILTER_MODE && packed) {
            filter.cutoff = 5;
        } else if (op == FILTER_MIDPOINT) {
            const esp_vision_libs_midpoint_config_t *m = config;
            if (packed) {
                // A mixed binary window yields floor(bias); uniform windows retain their value.
                filter.cutoff = m->bias == 1.0f ? 1 : 9;
            } else {
                for (size_t i = 0; i < sizeof(midpoint_bias); ++i) {
                    midpoint_bias[i] = (uint8_t)((float)i * m->bias);
                }
                filter.midpoint_bias = midpoint_bias;
            }
        }
    }
    if (source->width != destination->width || source->height != destination->height ||
            source->format != destination->format) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_pair(source, roi, destination, config, config_size, filter.mask, true);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!evl_image_capacity(destination)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_context_overlaps(context, source->data, source->size_bytes) ||
            evl_context_overlaps(context, destination->data, destination->capacity_bytes) ||
            (filter.mask && evl_context_overlaps(context, filter.mask->data, filter.mask->size_bytes))) {
        status = ESP_VISION_LIBS_INVALID_ARGUMENT;
    } else {
        const bool hat_row = !packed && (op == FILTER_TOP_HAT || op == FILTER_BLACK_HAT);
        const size_t rows = compound ? (hat_row ? 4 : 3) :
                            source->data == destination->data ? 2 : 0;
        const size_t row_bytes = evl_image_row_bytes(source->width, source->format);
        size_t bytes = 0;
        if (rgb565 && op == FILTER_MEAN && rows) {
            if (!evl_rgb565_mean_workspace(source->width, &bytes)) {
                status = ESP_VISION_LIBS_NO_MEMORY;
            }
        } else if (rows && row_bytes > SIZE_MAX / rows) {
            status = ESP_VISION_LIBS_NO_MEMORY;
        } else {
            bytes = row_bytes * rows;
        }
        const evl_workspace_mark_t mark = evl_workspace_mark(context);
        void *scratch = NULL;
        if (bytes) {
            const evl_pool_t pool = evl_workspace_available(context, EVL_POOL_INTERNAL, 1) >= bytes ?
                                    EVL_POOL_INTERNAL : EVL_POOL_PSRAM;
            status = evl_workspace_alloc(context, pool, bytes, 1, &scratch);
        }
        if (status == ESP_VISION_LIBS_OK) {
            if (compound) {
                // The legacy simple edge detector applies to the entire frame.
                gray3_compound_filter(source, op == FILTER_EDGES ? NULL : roi, filter, scratch, destination);
            } else {
                gray3_filter(source, roi, filter, scratch, destination);
            }
            status = evl_workspace_restore(context, mark);
        }
    }
    evl_context_leave(context);
    return status;
}
