/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"
#include "evl_yuv422.h"
#include "validation_image.h"
#if defined(ESP_VISION_LIBS_USE_PPA_SRM)
#include "evl_ppa.h"
#endif
#if defined(ESP_VISION_LIBS_RISCV_PIE_CONVERSION)
#include "conversion_pie.h"
#endif

#include <string.h>

#if defined(ESP_VISION_LIBS_RISCV_PIE_AREA)
void evl_pie_gray_area_half(const uint8_t *top, const uint8_t *bottom, uint8_t *out, uint32_t pixels);
#endif

#if defined(ESP_VISION_LIBS_RISCV_PIE_CONVERSION) && (defined(CONFIG_IDF_TARGET_ESP32S31) || defined(CONFIG_IDF_TARGET_ESP32P4))
// The one-byte side fixes the pixel offset modulo 16. For YUV to
// RGB565 both sides have two-byte pixels and chroma is shared in pairs.
static inline uint32_t conversion_prefix(const uint8_t *in, size_t input_bytes,
                                         uint8_t *out, size_t output_bytes)
{
    uint32_t skip;
    if (input_bytes == 1) {
        skip = -(uintptr_t)in & 15U;
    } else if (output_bytes == 1) {
        skip = -(uintptr_t)out & 15U;
    } else {
        skip = (-(uintptr_t)in & 15U) / 2;
        if (skip & 1U) {
            return 0;
        }
    }
    if ((((uintptr_t)in + skip * input_bytes) | ((uintptr_t)out + skip * output_bytes)) & 15U) {
        return 0;
    }
    return skip;
}
#endif

static size_t packed_pixel_bytes(esp_vision_libs_pixel_format_t format)
{
    switch (format) {
    case ESP_VISION_LIBS_GRAY8:
        return 1;
    case ESP_VISION_LIBS_RGB565_LE:
        return 2;
    case ESP_VISION_LIBS_RGB888:
        return 3;
    default:
        return 0;
    }
}

static void write_converted_pixel(const uint8_t *pixel, size_t input_bytes, uint8_t *out, size_t output_bytes)
{
    if (output_bytes == input_bytes) {
        memcpy(out, pixel, output_bytes);
        return;
    }
    unsigned r, g, b;
    if (input_bytes == 1) {
        r = g = b = pixel[0];
    } else {
        // RGB888-to-narrow conversions use the same RGB565 quantization as the existing adapter.
        const unsigned packed = input_bytes == 2 ? pixel[0] | (unsigned)pixel[1] << 8 :
                                ((unsigned)pixel[0] & 248) << 8 | ((unsigned)pixel[1] & 252) << 3 | pixel[2] >> 3;
        r = packed >> 11;
        g = (packed >> 5) & 63;
        b = packed & 31;
        r = (r << 3) | (r >> 2);
        g = (g << 2) | (g >> 4);
        b = (b << 3) | (b >> 2);
    }
    if (output_bytes == 1) {
        out[0] = (r * 38 + g * 75 + b * 15) >> 7;
    } else if (output_bytes == 2) {
        const unsigned packed = (r & 248) << 8 | (g & 252) << 3 | b >> 3;
        out[0] = packed;
        out[1] = packed >> 8;
    } else {
        out[0] = r;
        out[1] = g;
        out[2] = b;
    }
}

#if defined(CONFIG_IDF_TARGET_ESP32S31)
static inline unsigned rgb565_luma(unsigned pixel)
{
    const uint32_t rb5 = ((uint32_t)(pixel >> 11) << 16) | (pixel & 31);
    const uint32_t rb8 = (rb5 << 3) | ((rb5 >> 2) & 0x00070007u);
    const unsigned green = ((pixel >> 3) & 252) | ((pixel >> 9) & 3);
    /* The low 16 bits of the product cannot carry into the weighted red
     * and blue sum in the high 16 bits because blue * 38 <= 9690. */
    const unsigned rb = (rb8 * ((15u << 16) | 38u)) >> 16;
    return (rb + green * 75) >> 7;
}

static void rgb565_to_gray_row(const uint8_t *in, uint8_t *out, uint32_t width)
{
    // Sequential word I/O avoids the two additional per-pixel table loads on S31.
    if (!((uintptr_t)in & 3) && !((uintptr_t)out & 1)) {
        in = __builtin_assume_aligned(in, 4);
        out = __builtin_assume_aligned(out, 2);
        for (; width >= 2; width -= 2, in += 4, out += 2) {
            uint32_t pair;
            memcpy(&pair, in, sizeof(pair));
            const uint16_t gray = rgb565_luma(pair & 65535u) | (rgb565_luma(pair >> 16) << 8);
            memcpy(out, &gray, sizeof(gray));
        }
    }
    for (; width; --width, in += 2, ++out) {
        *out = rgb565_luma(in[0] | (unsigned)in[1] << 8);
    }
}
#else
/* Green spans both bytes. Bit replication introduces no carries between
 * their contributions, so two byte-indexed sums preserve the exact luma. */
#define EXPAND_RGB5(value) (((value) << 3) | ((value) >> 2))
#define LUMA_LOW_BYTE(value) (75 * (((value) >> 5) << 2) + 15 * EXPAND_RGB5((value) & 31))
#define LUMA_HIGH_BYTE(value) (38 * EXPAND_RGB5((value) >> 3) + 75 * ((((value) & 7) << 5) | (((value) >> 1) & 3)))
#define TABLE_4(entry, base) entry(base), entry((base) + 1), entry((base) + 2), entry((base) + 3)
#define TABLE_16(entry, base) TABLE_4(entry, base), TABLE_4(entry, (base) + 4), \
    TABLE_4(entry, (base) + 8), TABLE_4(entry, (base) + 12)
#define TABLE_64(entry, base) TABLE_16(entry, base), TABLE_16(entry, (base) + 16), \
    TABLE_16(entry, (base) + 32), TABLE_16(entry, (base) + 48)
#define TABLE_256(entry) TABLE_64(entry, 0), TABLE_64(entry, 64), TABLE_64(entry, 128), TABLE_64(entry, 192)

static const uint16_t rgb565_luma_low[256] = {TABLE_256(LUMA_LOW_BYTE)};
static const uint16_t rgb565_luma_high[256] = {TABLE_256(LUMA_HIGH_BYTE)};

#undef TABLE_256
#undef TABLE_64
#undef TABLE_16
#undef TABLE_4
#undef LUMA_HIGH_BYTE
#undef LUMA_LOW_BYTE
#undef EXPAND_RGB5

static void rgb565_to_gray_row(const uint8_t *in, uint8_t *out, uint32_t width)
{
    for (uint32_t x = 0; x < width; ++x) {
        out[x] = (rgb565_luma_low[in[x * 2]] + rgb565_luma_high[in[x * 2 + 1]]) >> 7;
    }
}
#endif

#if defined(__XTENSA__) && defined(__GNUC__)
/* These aligned pixel pairs can still be backed by byte-array storage. */
typedef uint16_t gray_pair_t __attribute__((__may_alias__));
typedef uint32_t rgb565_pair_t __attribute__((__may_alias__));
#endif

static void gray_to_rgb565_row(const uint8_t *in, uint8_t *out, uint32_t width)
{
#if defined(ESP_VISION_LIBS_XTENSA_PIE_PIXEL) || defined(CONFIG_IDF_TARGET_ESP32S31)
    // Only six bits of gray survive RGB565 quantization. Use the same
    // halfword store for an unaligned source, odd stride or a vector tail.
    if (!((uintptr_t)out & 1U)) {
        typedef uint16_t rgb565_t __attribute__((__may_alias__));
        static const uint16_t gray6[64] = {
            0x0000, 0x0020, 0x0841, 0x0861, 0x1082, 0x10a2, 0x18c3, 0x18e3,
            0x2104, 0x2124, 0x2945, 0x2965, 0x3186, 0x31a6, 0x39c7, 0x39e7,
            0x4208, 0x4228, 0x4a49, 0x4a69, 0x528a, 0x52aa, 0x5acb, 0x5aeb,
            0x630c, 0x632c, 0x6b4d, 0x6b6d, 0x738e, 0x73ae, 0x7bcf, 0x7bef,
            0x8410, 0x8430, 0x8c51, 0x8c71, 0x9492, 0x94b2, 0x9cd3, 0x9cf3,
            0xa514, 0xa534, 0xad55, 0xad75, 0xb596, 0xb5b6, 0xbdd7, 0xbdf7,
            0xc618, 0xc638, 0xce59, 0xce79, 0xd69a, 0xd6ba, 0xdedb, 0xdefb,
            0xe71c, 0xe73c, 0xef5d, 0xef7d, 0xf79e, 0xf7be, 0xffdf, 0xffff,
        };
        rgb565_t *dst = (rgb565_t *)out;
#if defined(CONFIG_IDF_TARGET_ESP32S31) && defined(__GNUC__)
#pragma GCC unroll 4
#endif
        for (uint32_t i = 0; i < width; ++i) {
            dst[i] = gray6[in[i] >> 2];
        }
        return;
    }
#endif
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (!((uintptr_t)in & 1) && !((uintptr_t)out & 3)) {
        in = __builtin_assume_aligned(in, 2);
        out = __builtin_assume_aligned(out, 4);
        for (; width >= 2; width -= 2, in += 2, out += 4) {
#if defined(__XTENSA__) && defined(__GNUC__)
            const uint16_t pair = *(const gray_pair_t *)in;
#else
            uint16_t pair;
            memcpy(&pair, in, sizeof(pair));
#endif
            const uint32_t pixels = (pair & 255u) | ((uint32_t)(pair >> 8) << 16);
            const uint32_t packed = ((pixels & 0x00f800f8u) << 8)
                                    | ((pixels & 0x00fc00fcu) << 3)
                                    | ((pixels >> 3) & 0x001f001fu);
#if defined(__XTENSA__) && defined(__GNUC__)
            *(rgb565_pair_t *)out = packed;
#else
            memcpy(out, &packed, sizeof(packed));
#endif
        }
    }
#endif
    for (; width; --width, ++in, out += 2) {
        const unsigned gray = *in;
        out[0] = ((gray & 28) << 3) | (gray >> 3);
        out[1] = (gray & 248) | (gray >> 5);
    }
}

static void rgb565_nearest_row(const uint8_t *in, uint8_t *out, uint32_t width, uint32_t count, uint32_t step)
{
    uint32_t coord = 0;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (!(((uintptr_t)in | (uintptr_t)out) & 1)) {
        in = __builtin_assume_aligned(in, 2);
        out = __builtin_assume_aligned(out, 2);
        for (uint32_t x = 0; x < count; ++x, coord += step, out += 2) {
            const uint32_t sx = (coord >> 16) < width ? coord >> 16 : width - 1;
            memcpy(out, in + sx * 2, 2);
        }
        return;
    }
#endif
    for (uint32_t x = 0; x < count; ++x, coord += step, out += 2) {
        const uint32_t sx = (coord >> 16) < width ? coord >> 16 : width - 1;
        out[0] = in[sx * 2];
        out[1] = in[sx * 2 + 1];
    }
}

static void image_sample_row(const uint8_t *in, size_t in_bytes, uint8_t *out, size_t out_bytes,
                             uint32_t width, uint32_t count, uint32_t step)
{
    if (step == 65536 && width == count) {
        if (in_bytes == out_bytes) {
            memcpy(out, in, width * in_bytes);
        } else if (in_bytes == 1 && out_bytes == 2) {
            gray_to_rgb565_row(in, out, width);
        } else if (in_bytes == 2 && out_bytes == 1) {
            rgb565_to_gray_row(in, out, width);
        } else {
            for (uint32_t x = 0; x < width; ++x) {
                write_converted_pixel(in + x * in_bytes, in_bytes, out + x * out_bytes, out_bytes);
            }
        }
    } else if (in_bytes == out_bytes && in_bytes <= 2 && count &&
               ((uint64_t)(count - 1) * step >> 16) < width) {
        // The last fixed-point sample bounds every preceding index. Keep
        // the original step and rounding, including fractional scales.
        uint32_t acc = 0;
        if (in_bytes == 1) {
            for (uint32_t x = 0; x < count; ++x, acc += step) {
                out[x] = in[acc >> 16];
            }
        } else {
            for (uint32_t x = 0; x < count; ++x, acc += step) {
                memcpy(out + 2 * x, in + 2 * (acc >> 16), 2);
            }
        }
    } else if (in_bytes == 2 && out_bytes == 2) {
        rgb565_nearest_row(in, out, width, count, step);
    } else {
        uint32_t acc = 0;
        for (uint32_t x = 0; x < count; ++x, acc += step) {
            const uint32_t sx = (acc >> 16) < width ? acc >> 16 : width - 1;
            if (in_bytes == 1 && out_bytes == 1) {
                out[x] = in[sx];
            } else {
                write_converted_pixel(in + sx * in_bytes, in_bytes, out + x * out_bytes, out_bytes);
            }
        }
    }
}

static unsigned read_rgb565_le(const uint8_t *pixel)
{
    return pixel[0] | ((unsigned)pixel[1] << 8);
}

static void write_rgb565_le(uint8_t *pixel, unsigned value)
{
    pixel[0] = value;
    pixel[1] = value >> 8;
}

static int clamp_sample_index(int index, int last)
{
    return index < 0 ? 0 : (index > last ? last : index);
}

static unsigned yuv_rgb565(unsigned y, int red, int green, int blue)
{
    const unsigned r = clamp_sample_index((int)y + red, 255);
    const unsigned g = clamp_sample_index((int)y - green, 255);
    const unsigned b = clamp_sample_index((int)y + blue, 255);
    return ((r & 248) << 8) | ((g & 252) << 3) | (b >> 3);
}

typedef struct {
    int red, green, blue;
} yuv_rgb565_chroma_t;

static inline yuv_rgb565_chroma_t yuv_rgb565_chroma(unsigned u, unsigned v)
{
    const int cb = (int)(EVL_YUV422_CB_FIRST(1) ? u : v) - 128;
    const int cr = (int)(EVL_YUV422_CB_FIRST(1) ? v : u) - 128;
    // Match the decoder's integer coefficients and rounding for each chroma pair.
    return (yuv_rgb565_chroma_t) {
        (179 * cr) >> 7, (44 * cb + 91 * cr) >> 7, (227 * cb) >> 7
    };
}

static void yuv_rgb565_pair(const uint8_t *in, uint8_t *out, unsigned first, unsigned count,
                            unsigned u, unsigned v)
{
    const yuv_rgb565_chroma_t color = yuv_rgb565_chroma(u, v);
    for (unsigned i = 0; i < count; ++i) {
        write_rgb565_le(out + 2 * i, yuv_rgb565(in[2 * (first + i)], color.red, color.green, color.blue));
    }
}

static void yuv422_nearest_row(const uint8_t *row, uint8_t *out, uint32_t left,
                               uint32_t count, uint32_t source_width, bool yvyu, size_t output_bytes)
{
    if (output_bytes == 1) {
#if (defined(CONFIG_IDF_TARGET_ESP32P4) || defined(CONFIG_IDF_TARGET_ESP32S31)) && defined(__GNUC__)
        // Amortize loop control when the YUV and gray spans cannot align together.
#pragma GCC unroll 4
#endif
        for (uint32_t x = 0; x < count; ++x) {
            out[x] = row[2 * (left + x)];
        }
        return;
    }
    if (source_width == 1) {
        write_rgb565_le(out, yuv_rgb565(row[0], 0, 0, 0));
        return;
    }

    const unsigned u_offset = yvyu ? 3 : 1;
    const unsigned v_offset = 4 - u_offset;
    const uint8_t *in = row + 2 * left;
    if (left & 1) {
        // The leading odd pixel shares chroma with the preceding even pixel.
        yuv_rgb565_pair(in - 2, out, 1, 1, (in - 2)[u_offset], (in - 2)[v_offset]);
        ++left;
        --count;
        in += 2;
        out += 2;
    }
#if defined(__GNUC__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (!(((uintptr_t)in | (uintptr_t)out) & 3U)) {
        in = __builtin_assume_aligned(in, 4);
        out = __builtin_assume_aligned(out, 4);
        const unsigned u_shift = 8 * u_offset, v_shift = 8 * v_offset;
        for (; count >= 2; count -= 2, left += 2, in += 4, out += 4) {
            uint32_t pair;
            memcpy(&pair, in, sizeof(pair));
            const yuv_rgb565_chroma_t color = yuv_rgb565_chroma((pair >> u_shift) & 255, (pair >> v_shift) & 255);
            const uint32_t first = yuv_rgb565(pair & 255, color.red, color.green, color.blue);
            const uint32_t second = yuv_rgb565((pair >> 16) & 255, color.red, color.green, color.blue);
            const uint32_t rgb = first | (second << 16);
            memcpy(out, &rgb, sizeof(rgb));
        }
    }
#endif
    for (; count >= 2; count -= 2, left += 2, in += 4, out += 4) {
        yuv_rgb565_pair(in, out, 0, 2, in[u_offset], in[v_offset]);
    }
    if (count) {
        // The last even pixel in an odd source row borrows the preceding
        // chroma sample. An odd ROI may end before the other pixel of a pair.
        const uint8_t other = left + 1 < source_width ? in[3] : in[-1];
        yuv_rgb565_pair(in, out, 0, 1, yvyu ? other : in[1], yvyu ? in[1] : other);
    }
}

static unsigned rgb565_box2x2(unsigned a, unsigned b, unsigned c, unsigned d)
{
    // The red and blue sums occupy separate fields even after adding four pixels and the rounding bias.
    const unsigned rb = (a & 0xf81f) + (b & 0xf81f) + (c & 0xf81f) + (d & 0xf81f) + 0x1002;
    const unsigned g = (a & 0x07e0) + (b & 0x07e0) + (c & 0x07e0) + (d & 0x07e0) + 0x0040;
    return ((rb >> 2) & 0xf81f) | ((g >> 2) & 0x07e0);
}

static unsigned rgb565_box_edge(const uint8_t *in, size_t stride, unsigned rows, unsigned cols)
{
    unsigned r = 0, g = 0, b = 0;
    for (unsigned y = 0; y < rows; ++y) {
        const uint8_t *row = in + (size_t)y * stride;
        for (unsigned x = 0; x < cols; ++x) {
            const unsigned pixel = read_rgb565_le(row + x * 2);
            r += pixel >> 11;
            g += (pixel >> 5) & 63;
            b += pixel & 31;
        }
    }
    const unsigned area = rows * cols, bias = area / 2;
    return ((r + bias) / area << 11) | ((g + bias) / area << 5) | (b + bias) / area;
}

static void rgb565_area_half_row(const uint8_t *in, size_t stride, uint8_t *out,
                                 uint32_t count, unsigned rows, bool extra_col)
{
    const uint32_t pairs = count - extra_col;
    if (rows == 2) {
        const uint8_t *next = in + stride;
        for (uint32_t x = 0; x < pairs; ++x) {
            const size_t i = x * 4;
            const unsigned pixel = rgb565_box2x2(read_rgb565_le(in + i), read_rgb565_le(in + i + 2),
                                                 read_rgb565_le(next + i), read_rgb565_le(next + i + 2));
            write_rgb565_le(out + x * 2, pixel);
        }
    } else {
        for (uint32_t x = 0; x < pairs; ++x) {
            write_rgb565_le(out + x * 2, rgb565_box_edge(in + x * 4, stride, 3, 2));
        }
    }
    if (extra_col) {
        write_rgb565_le(out + pairs * 2, rgb565_box_edge(in + pairs * 4, stride, rows, 3));
    }
}

static void gray_area_half_row(const uint8_t *in, size_t stride, uint8_t *out,
                               uint32_t count, unsigned rows, bool extra_col, bool pie)
{
    const uint8_t *next = in + stride;
    const uint32_t pairs = count - extra_col;
    if (rows == 2) {
        uint32_t x = 0;
#if defined(ESP_VISION_LIBS_RISCV_PIE_AREA)
        if (pie && pairs >= 16 && !(((uintptr_t)in | (uintptr_t)next | (uintptr_t)out) & 15U)) {
            x = pairs & ~UINT32_C(15);
            evl_pie_gray_area_half(in, next, out, x);
        }
#else
        (void)pie;
#endif
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        if (!(((uintptr_t)in | (uintptr_t)next) & 3)) {
            const uint8_t *top_words = __builtin_assume_aligned(in, 4);
            const uint8_t *bottom_words = __builtin_assume_aligned(next, 4);
            const uint32_t lanes = UINT32_C(0x00ff00ff);
            for (; x + 1 < pairs; x += 2) {
                uint32_t a, b;
                const size_t i = x * 2;
                memcpy(&a, top_words + i, sizeof(a));
                memcpy(&b, bottom_words + i, sizeof(b));
                // A 2x2 sum fits in 10 bits, so the two halfword lanes are independent.
                const uint32_t sum = (a & lanes) + ((a >> 8) & lanes) +
                                     (b & lanes) + ((b >> 8) & lanes) + UINT32_C(0x00020002);
                out[x] = sum >> 2;
                out[x + 1] = sum >> 18;
            }
        }
#endif
        for (; x < pairs; ++x) {
            const size_t i = x * 2;
            out[x] = (in[i] + in[i + 1] + next[i] + next[i + 1] + 2) >> 2;
        }
    } else {
        const uint8_t *last = next + stride;
        for (uint32_t x = 0; x < pairs; ++x) {
            const size_t i = x * 2;
            const unsigned sum = in[i] + in[i + 1] + next[i] + next[i + 1] + last[i] + last[i + 1];
            out[x] = (sum + 3) / 6;
        }
    }
    if (extra_col) {
        const size_t i = pairs * 2;
        unsigned sum = in[i] + in[i + 1] + in[i + 2] + next[i] + next[i + 1] + next[i + 2];
        if (rows == 3) {
            const uint8_t *last = next + stride;
            sum += last[i] + last[i + 1] + last[i + 2];
        }
        const unsigned area = rows * 3;
        out[pairs] = (sum + area / 2) / area;
    }
}

/* The Q16 accumulator is biased by +1 so its integer part can be
 * decoded with an unsigned shift even for the first sample at -0.5. */
static int centered_index(uint32_t coord, int last)
{
    const int index = (int)(coord >> 16) - 1;
    return index < last ? index : last;
}

static int linear_mix(int a, int b, int fraction)
{
    return a + (((b - a) * fraction + 128) >> 8);
}

static void gray_linear_row(const uint8_t *top, const uint8_t *bottom, uint8_t *out,
                            uint32_t count, uint32_t step, int last, int fy, bool half)
{
    if (half) {
        // At 0.5x the first column repeats its edge and subsequent samples span disjoint pairs.
        out[0] = (top[0] + bottom[0] + 1) >> 1;
        for (uint32_t x = 1; x < count; ++x) {
            const uint32_t i = 2 * x - 1;
            const int left = (top[i] + bottom[i] + 1) >> 1;
            const int right = (top[i + 1] + bottom[i + 1] + 1) >> 1;
            out[x] = (left + right + 1) >> 1;
        }
        return;
    }
    int previous = -2;
    int left = 0, right = 0;
    uint32_t coord = 32768;
    for (uint32_t x = 0; x < count; ++x, coord += step) {
        const int i = centered_index(coord, last);
        if (i != previous) {
            const int i0 = clamp_sample_index(i, last);
            const int i1 = clamp_sample_index(i + 1, last);
            left = linear_mix(top[i0], bottom[i0], fy);
            right = linear_mix(top[i1], bottom[i1], fy);
            previous = i;
        }
        // Vertical rounding precedes horizontal rounding.
        out[x] = linear_mix(left, right, (coord >> 8) & 255);
    }
}

static unsigned rgb565_average_up(unsigned a, unsigned b)
{
    // Clear each channel's low bit before shifting so no bit crosses into the next channel.
    return (a | b) - (((a ^ b) & 0xf7deu) >> 1);
}

static void rgb565_linear_half_row(const uint8_t *top, const uint8_t *bottom, uint8_t *out, uint32_t count)
{
    write_rgb565_le(out, rgb565_average_up(read_rgb565_le(top), read_rgb565_le(bottom)));
    for (uint32_t x = 1; x < count; ++x) {
        const size_t i = (size_t)x * 4 - 2;
        const unsigned left = rgb565_average_up(read_rgb565_le(top + i), read_rgb565_le(bottom + i));
        const unsigned right = rgb565_average_up(read_rgb565_le(top + i + 2), read_rgb565_le(bottom + i + 2));
        write_rgb565_le(out + x * 2, rgb565_average_up(left, right));
    }
}

typedef struct {
    int w0, w1, w2, w3;
} cubic_weights_t;

static cubic_weights_t cubic_weights(uint32_t coord)
{
    const int f = (coord >> 1) & 32767;
    const int f2 = (f * f) >> 15;
    const int f3 = (f2 * f) >> 15;
    // Collect the fixed-point polynomial by input pixel, preserving both power truncations.
    return (cubic_weights_t) {
        2 * f2 - f - f3,
        65536 - 5 * f2 + 3 * f3,
        f + 4 * f2 - 3 * f3,
        f3 - f2,
    };
}

static int cubic_mix(cubic_weights_t w, int a, int b, int c, int d)
{
    return (w.w0 * a + w.w1 * b + w.w2 * c + w.w3 * d + 32768) >> 16;
}

static int cubic_mix_half(int a, int b, int c, int d)
{
    // At f = 0.5, the four weights are exactly [-1, 9, 9, -1] / 16.
    return (9 * (b + c) - a - d + 8) >> 4;
}

static uint8_t cubic_saturate(int value)
{
    return value < 0 ? 0 : (value > 255 ? 255 : value);
}

static int cubic_column(const uint8_t *const rows[4], int x, cubic_weights_t w)
{
    return cubic_mix(w, rows[0][x], rows[1][x], rows[2][x], rows[3][x]);
}

static int cubic_column_half(const uint8_t *const rows[4], uint32_t x)
{
    return cubic_mix_half(rows[0][x], rows[1][x], rows[2][x], rows[3][x]);
}

static void gray_cubic_row(const uint8_t *const rows[4], uint8_t *out,
                           uint32_t count, uint32_t step, int last, uint32_t y_coord, bool half)
{
    if (half) {
        int c = cubic_column_half(rows, 0), d = cubic_column_half(rows, 1);
        out[0] = cubic_saturate(cubic_mix_half(c, c, c, d));
        for (uint32_t x = 1; x < count; ++x) {
            // Adjacent output samples share two vertically filtered columns.
            const int a = c, b = d;
            c = cubic_column_half(rows, 2 * x);
            d = cubic_column_half(rows, 2 * x + 1);
            out[x] = cubic_saturate(cubic_mix_half(a, b, c, d));
        }
        return;
    }
    const cubic_weights_t wy = cubic_weights(y_coord);
    int previous = -2;
    int a = 0, b = 0, c = 0, d = 0;
    uint32_t coord = 32768;
    for (uint32_t x = 0; x < count; ++x, coord += step) {
        const int i = centered_index(coord, last);
        if (i != previous) {
            a = cubic_column(rows, clamp_sample_index(i - 1, last), wy);
            b = cubic_column(rows, clamp_sample_index(i, last), wy);
            c = cubic_column(rows, clamp_sample_index(i + 1, last), wy);
            d = cubic_column(rows, clamp_sample_index(i + 2, last), wy);
            previous = i;
        }
        // Overshoot from the vertical pass is part of the horizontal input.
        out[x] = cubic_saturate(cubic_mix(cubic_weights(coord), a, b, c, d));
    }
}

typedef struct {
    int red, green, blue;
} rgb565_cubic_sample_t;

static inline rgb565_cubic_sample_t rgb565_cubic_column_half(const uint8_t *const rows[4], uint32_t x)
{
    const size_t i = (size_t)x * 2;
    const unsigned a = read_rgb565_le(rows[0] + i);
    const unsigned b = read_rgb565_le(rows[1] + i);
    const unsigned c = read_rgb565_le(rows[2] + i);
    const unsigned d = read_rgb565_le(rows[3] + i);
    return (rgb565_cubic_sample_t) {
        cubic_mix_half(a >> 11, b >> 11, c >> 11, d >> 11),
                       cubic_mix_half((a >> 5) & 63, (b >> 5) & 63, (c >> 5) & 63, (d >> 5) & 63),
                       cubic_mix_half(a & 31, b & 31, c & 31, d & 31),
    };
}

static unsigned rgb565_cubic_pixel_half(rgb565_cubic_sample_t a, rgb565_cubic_sample_t b,
                                        rgb565_cubic_sample_t c, rgb565_cubic_sample_t d)
{
    // The vertical result stays signed until this final saturation.
    const int red = cubic_mix_half(a.red, b.red, c.red, d.red);
    const int green = cubic_mix_half(a.green, b.green, c.green, d.green);
    const int blue = cubic_mix_half(a.blue, b.blue, c.blue, d.blue);
    return ((unsigned)clamp_sample_index(red, 31) << 11) | ((unsigned)clamp_sample_index(green, 63) << 5) |
           (unsigned)clamp_sample_index(blue, 31);
}

static void rgb565_cubic_half_row(const uint8_t *const rows[4], uint8_t *out, uint32_t count)
{
    rgb565_cubic_sample_t c = rgb565_cubic_column_half(rows, 0);
    rgb565_cubic_sample_t d = rgb565_cubic_column_half(rows, 1);
    write_rgb565_le(out, rgb565_cubic_pixel_half(c, c, c, d));
    for (uint32_t x = 1; x < count; ++x) {
        // Adjacent output samples share two vertically filtered columns.
        const rgb565_cubic_sample_t a = c, b = d;
        c = rgb565_cubic_column_half(rows, 2 * x);
        d = rgb565_cubic_column_half(rows, 2 * x + 1);
        write_rgb565_le(out + x * 2, rgb565_cubic_pixel_half(a, b, c, d));
    }
}

// Keep a small group of adjacent source rows and destination rows active.
static void orient_transpose(const uint8_t *source, size_t source_stride,
                             const esp_vision_libs_transform_config_t *orientation,
                             size_t bytes, esp_vision_libs_image_buffer_t *destination)
{
    enum { tile = 16 };
    uint64_t last_yield = evl_port_now_us();
    for (uint32_t y0 = 0; y0 < destination->height; y0 += tile) {
        const uint32_t y_end = y0 + tile < destination->height ? y0 + tile : destination->height;
        for (uint32_t x0 = 0; x0 < destination->width; x0 += tile) {
            const uint32_t x_end = x0 + tile < destination->width ? x0 + tile : destination->width;
            for (uint32_t y = y0; y < y_end; ++y) {
                const uint32_t source_x = orientation->mirror_x ? destination->height - 1 - y : y;
                const uint8_t *column = source + (size_t)source_x * bytes;
                uint8_t *out = (uint8_t *)destination->data + (size_t)y * destination->stride_bytes;
                for (uint32_t x = x0; x < x_end; ++x) {
                    const uint32_t source_y = orientation->mirror_y ? destination->width - 1 - x : x;
                    const uint8_t *in = column + (size_t)source_y * source_stride;
                    out[x * bytes] = in[0];
                    if (bytes == 2) {
                        out[x * bytes + 1] = in[1];
                    }
                }
            }
        }
        if (evl_port_now_us() - last_yield >= UINT64_C(10000)) {
            evl_port_yield();
            last_yield = evl_port_now_us();
        }
    }
}

static esp_vision_libs_status_t image_sample_packed(esp_vision_libs_context_t context,
                                                    const esp_vision_libs_image_view_t *source,
                                                    const esp_vision_libs_rect_t *roi,
                                                    const void *config, size_t config_size,
                                                    float x_scale, float y_scale,
                                                    esp_vision_libs_interpolation_t interpolation,
                                                    const esp_vision_libs_transform_config_t *orientation,
                                                    esp_vision_libs_image_buffer_t *destination)
{
    const size_t output_bytes = packed_pixel_bytes(destination->format);
    const bool yuv = (source->format == ESP_VISION_LIBS_YUYV422 || source->format == ESP_VISION_LIBS_YVYU422) &&
                     (output_bytes == 1 || output_bytes == 2) &&
                     x_scale == 1 && y_scale == 1 && interpolation == ESP_VISION_LIBS_NEAREST;
    const size_t input_bytes = yuv ? 2 : packed_pixel_bytes(source->format);
    if (!input_bytes || !output_bytes || source->data == destination->data) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const uint32_t width = roi ? (uint32_t)roi->width : source->width;
    const uint32_t height = roi ? (uint32_t)roi->height : source->height;
    const bool gray = input_bytes == 1 && output_bytes == 1;
    const bool rgb565 = input_bytes == 2 && output_bytes == 2;
    const bool orient = orientation && (orientation->mirror_x || orientation->mirror_y || orientation->transpose);
    if (orient && (yuv || !(gray || rgb565) || x_scale != 1 || y_scale != 1 || interpolation != ESP_VISION_LIBS_NEAREST)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const bool exact_half = x_scale == 0.5f && y_scale == 0.5f &&
                            destination->width == width / 2 && destination->height == height / 2;
    if (interpolation >= ESP_VISION_LIBS_BILINEAR && !gray && !(rgb565 && exact_half)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (interpolation == ESP_VISION_LIBS_AREA && (!(gray || rgb565) || !exact_half)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const uint32_t x_step = (uint32_t)(65536.0f / x_scale);
    const uint32_t y_step = (uint32_t)(65536.0f / y_scale);
    if (interpolation >= ESP_VISION_LIBS_BILINEAR) {
        if ((x_step == 65536 && y_step == 65536) || width == 1 || height == 1) {
            interpolation = ESP_VISION_LIBS_NEAREST;
        } else if (interpolation == ESP_VISION_LIBS_BICUBIC && (width < 4 || height < 4)) {
            interpolation = ESP_VISION_LIBS_BILINEAR;
        }
    }
    const uint32_t x0 = roi ? (uint32_t)roi->x : 0, y0 = roi ? (uint32_t)roi->y : 0;
    esp_vision_libs_status_t status = evl_image_pair(source, roi, destination, config, config_size, NULL, false);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!evl_image_capacity(destination)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    if (context) {
        status = evl_context_enter(context);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
    }
    if (context && (evl_context_overlaps(context, source->data, source->size_bytes) ||
                    evl_context_overlaps(context, destination->data, destination->capacity_bytes))) {
        status = ESP_VISION_LIBS_INVALID_ARGUMENT;
    } else {
#if defined(ESP_VISION_LIBS_USE_PPA_SRM)
        const bool crop = roi && (x0 || y0 || width != source->width || height != source->height);
        /* For GRAY8, native row copying also handles a reversal of row order.
         * Keep that path for both measured platforms. */
        const bool gray_row_copy = gray && (!orientation || (!orientation->mirror_x && !orientation->transpose));
        if ((orient || crop) && (gray || rgb565) && !gray_row_copy && source->format == destination->format &&
                x_scale == 1 && y_scale == 1 && interpolation == ESP_VISION_LIBS_NEAREST) {
            const esp_vision_libs_status_t ppa = evl_ppa_try_srm(context, source, roi, orientation, destination);
            if (ppa != ESP_VISION_LIBS_UNSUPPORTED) {
                if (context) {
                    evl_context_leave(context);
                }
                return ppa;
            }
        }
#endif
        const size_t stride = source->stride_bytes;
        const uint8_t *base = (const uint8_t *)source->data + (size_t)y0 * stride + (size_t)x0 * input_bytes;
        if (orient && orientation->transpose) {
            orient_transpose(base, stride, orientation, input_bytes, destination);
            if (context) {
                evl_context_leave(context);
            }
            return status;
        }
        const bool half = x_step == 131072 && y_step == 131072 &&
                          destination->width <= width / 2 && destination->height <= height / 2;
        bool area_pie = false;
#if defined(ESP_VISION_LIBS_RISCV_PIE_AREA)
        area_pie = interpolation == ESP_VISION_LIBS_AREA && gray && evl_pie_task_allowed();
#endif
#if defined(ESP_VISION_LIBS_RISCV_PIE_COPY)
        const size_t copy_bytes = (size_t)width * 2;
        const bool copy = source->format == ESP_VISION_LIBS_RGB565_LE && source->format == destination->format &&
                          x_scale == 1 && y_scale == 1 && interpolation == ESP_VISION_LIBS_NEAREST &&
                          width == destination->width && (!orient || !orientation->mirror_x) &&
                          evl_pie_copy_allowed(base, destination->data, stride, destination->stride_bytes, copy_bytes);
#endif
        const int x_last = (int)width - 1, y_last = (int)height - 1;
#if defined(ESP_VISION_LIBS_RISCV_PIE_CONVERSION)
        const uint32_t vector_width = width & ~UINT32_C(15);
        const bool unit_conversion = !orient && source->format != destination->format && vector_width &&
                                     x_scale == 1 && y_scale == 1 && interpolation == ESP_VISION_LIBS_NEAREST;
#if defined(CONFIG_IDF_TARGET_ESP32S31)
        // Advancing one pixel adds the same amount to both products below.
        // A common 16-byte boundary requires their difference to be zero modulo 16.
        const uintptr_t offset = (uintptr_t)base * output_bytes - (uintptr_t)destination->data * input_bytes;
        const size_t advance = stride * output_bytes - destination->stride_bytes * input_bytes;
        // Reject a layout only if a nonzero low bit survives every row step.
        // A zero step preserves all four bits. Clamped rows may break the step.
        const size_t fixed = (advance - 1U) & ~advance & 15U;
        const bool possible = height != destination->height || !(offset & fixed);
#else
        const bool possible = true;
#endif
        evl_pie_conversion_blocks_fn *const conversion = unit_conversion && possible ?
                                                         evl_pie_conversion_for(source->format, destination->format, x0) : NULL;
#elif defined(ESP_VISION_LIBS_XTENSA_PIE_PIXEL)
        const uint32_t vector_width = width & ~UINT32_C(15);
        void (*conversion)(const uint8_t *, uint8_t *, uint32_t) = NULL;
        const bool aligned_rows = !(((uintptr_t)base | (uintptr_t)destination->data |
                                     stride | destination->stride_bytes) & 15U);
        if (!orient && aligned_rows && vector_width && x_scale == 1 && y_scale == 1 &&
                width == destination->width && height == destination->height &&
                interpolation == ESP_VISION_LIBS_NEAREST) {
            if (source->format == ESP_VISION_LIBS_GRAY8 && destination->format == ESP_VISION_LIBS_RGB565_LE) {
                conversion = evl_s3_gray_rgb565_blocks;
            } else if (source->format == ESP_VISION_LIBS_RGB565_LE && destination->format == ESP_VISION_LIBS_GRAY8) {
                conversion = evl_s3_rgb565_gray_blocks;
            } else if (yuv && destination->format == ESP_VISION_LIBS_GRAY8) {
                conversion = evl_s3_yuv422_gray_blocks;
            }
            if (conversion && !evl_xtensa_pie_task_allowed()) {
                conversion = NULL;
            }
        }
#endif
        uint32_t y_acc = 0;
        uint64_t last_yield = evl_port_now_us();
        for (uint32_t y = 0; y < destination->height; ++y) {
            uint8_t *out = (uint8_t *)destination->data + (size_t)y * destination->stride_bytes;
            if (interpolation >= ESP_VISION_LIBS_BILINEAR) {
                const uint32_t coord = y_acc + 32768;
                const int sy = centered_index(coord, y_last);
                const uint8_t *top = base + (size_t)clamp_sample_index(sy, y_last) * stride;
                const uint8_t *bottom = base + (size_t)clamp_sample_index(sy + 1, y_last) * stride;
                if (interpolation == ESP_VISION_LIBS_BILINEAR) {
                    if (rgb565) {
                        rgb565_linear_half_row(top, bottom, out, destination->width);
                    } else {
                        gray_linear_row(top, bottom, out, destination->width, x_step, x_last, (coord >> 8) & 255, half);
                    }
                } else {
                    const uint8_t *rows[4] = {
                        base + (size_t)clamp_sample_index(sy - 1, y_last) * stride, top, bottom,
                        base + (size_t)clamp_sample_index(sy + 2, y_last) * stride,
                    };
                    if (rgb565) {
                        rgb565_cubic_half_row(rows, out, destination->width);
                    } else {
                        gray_cubic_row(rows, out, destination->width, x_step, x_last, coord, half);
                    }
                }
            } else {
                const uint32_t sy = (y_acc >> 16) < height ? y_acc >> 16 : height - 1;
                const uint32_t row = orient && orientation->mirror_y ? height - 1 - sy : sy;
                const uint8_t *in = base + (size_t)row * stride;
                if (interpolation == ESP_VISION_LIBS_AREA) {
                    // The integral AREA footprint includes the extra pixel when its exclusive end reaches the last index.
                    const unsigned rows = 2 + ((height & 1) && y + 1 == destination->height);
                    if (gray) {
                        gray_area_half_row(in, stride, out, destination->width, rows, width & 1, area_pie);
                    } else {
                        rgb565_area_half_row(in, stride, out, destination->width, rows, width & 1);
                    }
#if defined(ESP_VISION_LIBS_RISCV_PIE_COPY)
                } else if (copy) {
                    evl_pie_copy_row(in, out, copy_bytes);
#endif
                } else if (orient && orientation->mirror_x) {
                    for (uint32_t x = 0; x < width; ++x) {
                        const uint8_t *pixel = in + (size_t)(width - 1 - x) * input_bytes;
                        out[x * input_bytes] = pixel[0];
                        if (input_bytes == 2) {
                            out[x * input_bytes + 1] = pixel[1];
                        }
                    }
                } else {
                    uint32_t processed = 0;
#if defined(ESP_VISION_LIBS_RISCV_PIE_CONVERSION)
                    if (conversion && !(((uintptr_t)in | (uintptr_t)out) & 15)) {
                        conversion(in, out, vector_width);
                        processed = vector_width;
#if (defined(CONFIG_IDF_TARGET_ESP32S31) || defined(CONFIG_IDF_TARGET_ESP32P4))
                    } else if (conversion && width >= 64) {
                        const uint32_t prefix = conversion_prefix(in, input_bytes, out, output_bytes);
                        if (prefix) {
                            if (yuv) {
                                yuv422_nearest_row(in - (size_t)x0 * 2, out, x0, prefix, source->width,
                                                   source->format == ESP_VISION_LIBS_YVYU422, output_bytes);
                            } else {
                                image_sample_row(in, input_bytes, out, output_bytes, prefix, prefix, x_step);
                            }
                            const uint32_t pixels = (width - prefix) & ~UINT32_C(15);
                            conversion(in + prefix * input_bytes, out + prefix * output_bytes, pixels);
                            processed = prefix + pixels;
                        }
#endif
                    }
#elif defined(ESP_VISION_LIBS_XTENSA_PIE_PIXEL)
                    if (conversion) {
                        conversion(in, out, vector_width);
                        processed = vector_width;
                    }
#endif
                    if (!processed || processed < width) {
                        out += (size_t)processed * output_bytes;
                        if (yuv) {
                            yuv422_nearest_row(in - (size_t)x0 * 2, out, x0 + processed, width - processed,
                                               source->width, source->format == ESP_VISION_LIBS_YVYU422, output_bytes);
                        } else {
                            image_sample_row(in + (size_t)processed * input_bytes, input_bytes, out, output_bytes,
                                             width - processed, destination->width - processed, x_step);
                        }
                    }
                }
            }
            y_acc += y_step;
#if defined(CONFIG_IDF_TARGET_ESP32P4)
            // Bound each batch to 504 nearest-neighbor pixels before reading the yield timer.
            if (destination->width < 64 && interpolation == ESP_VISION_LIBS_NEAREST && (y & 7U) != 7U) {
                continue;
            }
#endif
            const uint64_t now = evl_port_now_us();
            if (now - last_yield >= UINT64_C(10000)) {
                evl_port_yield();
                last_yield = evl_port_now_us();
            }
        }
    }
    if (context) {
        evl_context_leave(context);
    }
    return status;
}

esp_vision_libs_status_t esp_vision_libs_image_resize(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_resize_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_enum(config->interpolation, ESP_VISION_LIBS_BICUBIC))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const uint32_t width = roi ? (uint32_t)roi->width : source->width;
    const uint32_t height = roi ? (uint32_t)roi->height : source->height;
    const esp_vision_libs_status_t status = image_sample_packed(context, source, roi, config, sizeof(*config),
                                                                (float)destination->width / width,
                                                                (float)destination->height / height,
                                                                config->interpolation, NULL, destination);
    if (status != ESP_VISION_LIBS_UNSUPPORTED) {
        return status;
    }
    return evl_image_backend_transform_run(context, TRANSFORM_RESIZE, source, roi, config, destination);
}

esp_vision_libs_status_t esp_vision_libs_image_convert(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_destination(destination))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (destination->width != (roi ? (uint32_t)roi->width : source->width) ||
            destination->height != (roi ? (uint32_t)roi->height : source->height)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const esp_vision_libs_status_t status = image_sample_packed(context, source, roi, NULL, 0, 1, 1,
                                                                ESP_VISION_LIBS_NEAREST, NULL, destination);
    if (status != ESP_VISION_LIBS_UNSUPPORTED) {
        return status;
    }
    return evl_image_backend_transform_run(context, TRANSFORM_CONVERT, source, roi, NULL, destination);
}

static bool colorize_formats(const esp_vision_libs_image_view_t *source,
                             const esp_vision_libs_image_buffer_t *destination)
{
    return (source->format == ESP_VISION_LIBS_GRAY8 || source->format == ESP_VISION_LIBS_GRAY1) &&
           (destination->format == ESP_VISION_LIBS_RGB565_LE || destination->format == ESP_VISION_LIBS_RGB888);
}

static void write_palette_pixel(uint8_t *out, size_t bytes, uint16_t color)
{
    if (bytes == 2) {
        write_rgb565_le(out, color);
    } else {
        const uint8_t pixel[2] = {color, color >> 8};
        write_converted_pixel(pixel, 2, out, 3);
    }
}

static esp_vision_libs_status_t image_colorize_direct(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const void *config, size_t config_size,
    const uint16_t *palette,
    esp_vision_libs_image_buffer_t *destination)
{
    const uint32_t width = roi ? (uint32_t)roi->width : source->width;
    const uint32_t height = roi ? (uint32_t)roi->height : source->height;
    if (destination->width != width || destination->height != height ||
            evl_image_readonly_alias(destination, palette, 256 * sizeof(*palette))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_pair(source, roi, destination, config, config_size, NULL, false);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!evl_image_capacity(destination)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    if (context) {
        status = evl_context_enter(context);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
    }
    if (context && (evl_context_overlaps(context, source->data, source->size_bytes) ||
                    evl_context_overlaps(context, destination->data, destination->capacity_bytes))) {
        status = ESP_VISION_LIBS_INVALID_ARGUMENT;
    } else {
        const uint32_t x0 = roi ? (uint32_t)roi->x : 0, y0 = roi ? (uint32_t)roi->y : 0;
        const size_t bytes = packed_pixel_bytes(destination->format);
        const bool bitmap = source->format == ESP_VISION_LIBS_GRAY1;
        const uint8_t *base = (const uint8_t *)source->data + (size_t)y0 * source->stride_bytes;
        uint64_t last_yield = evl_port_now_us();
        for (uint32_t y = 0; y < height; ++y) {
            const uint8_t *in = base + (size_t)y * source->stride_bytes;
            uint8_t *out = (uint8_t *)destination->data + (size_t)y * destination->stride_bytes;
            if (bitmap) {
                for (uint32_t x = 0; x < width; ++x) {
                    const uint32_t col = x0 + x;
                    const unsigned bit = (in[col / 8] >> (col % 8)) & 1;
                    write_palette_pixel(out + bytes * x, bytes, palette[bit * 255]);
                }
            } else if (bytes == 2) {
                in += x0;
                uint32_t x = 0;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
                if (!((uintptr_t)out & 1)) {
                    uint8_t *aligned = __builtin_assume_aligned(out, 2);
                    for (; x < width; ++x) {
                        memcpy(aligned + 2 * x, palette + in[x], 2);
                    }
                }
#endif
                for (; x < width; ++x) {
                    write_rgb565_le(out + 2 * x, palette[in[x]]);
                }
            } else {
                in += x0;
                for (uint32_t x = 0; x < width; ++x) {
                    write_palette_pixel(out + 3 * x, 3, palette[in[x]]);
                }
            }
            if (evl_port_now_us() - last_yield >= UINT64_C(10000)) {
                evl_port_yield();
                last_yield = evl_port_now_us();
            }
        }
    }
    if (context) {
        evl_context_leave(context);
    }
    return status;
}

esp_vision_libs_status_t esp_vision_libs_image_colorize(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_colorize_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            config->palette_count == 256 && evl_api_array(config->palette, 256, sizeof(uint16_t)) &&
            (uintptr_t)config->palette % _Alignof(uint16_t) == 0 &&
            !evl_image_readonly_alias(destination, config->palette, 256 * sizeof(uint16_t)))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!colorize_formats(source, destination)) {
        return evl_image_backend_transform_run(context, TRANSFORM_COLORIZE, source, roi, config, destination);
    }
    return image_colorize_direct(context, source, roi, config, sizeof(*config), config->palette, destination);
}

esp_vision_libs_status_t esp_vision_libs_image_transform(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_transform_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_transform(config, source->width, source->height) &&
            config->aspect == ESP_VISION_LIBS_ASPECT_EXPLICIT &&
            !config->center &&
            config->black_background)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    float width = (float)(roi ? (uint32_t)roi->width : source->width) * config->x_scale;
    float height = (float)(roi ? (uint32_t)roi->height : source->height) * config->y_scale;
    if (width < 1 || height < 1 || width >= 32768 || height >= 32768 ||
            destination->width != (uint32_t)(config->transpose ? height : width) ||
            destination->height != (uint32_t)(config->transpose ? width : height)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config->color_palette && !config->alpha_palette && !config->mask &&
            config->rgb_channel == -1 && config->alpha == 255 &&
            !config->mirror_x && !config->mirror_y && !config->transpose &&
            !config->apply_palette_first && !config->extract_channel_first &&
            config->x_scale == 1 && config->y_scale == 1 && config->interpolation == ESP_VISION_LIBS_NEAREST &&
            source->data != destination->data && colorize_formats(source, destination) &&
            (uintptr_t)config->color_palette % _Alignof(uint16_t) == 0) {
        return image_colorize_direct(context, source, roi, config, sizeof(*config), config->color_palette, destination);
    }
    if (!config->mask && !config->color_palette && !config->alpha_palette &&
            config->rgb_channel == -1 && config->alpha == 255) {
        const esp_vision_libs_status_t status = image_sample_packed(context, source, roi, config, sizeof(*config),
                                                                    config->x_scale, config->y_scale,
                                                                    config->interpolation, config, destination);
        if (status != ESP_VISION_LIBS_UNSUPPORTED) {
            return status;
        }
    }
    return evl_image_backend_transform_run(context, TRANSFORM_TRANSFORM, source, roi, config, destination);
}
