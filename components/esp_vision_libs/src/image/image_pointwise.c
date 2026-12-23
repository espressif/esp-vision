/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"
#if defined(ESP_PLATFORM)
#include "sdkconfig.h"
#endif
#include "validation_image.h"

#include <string.h>

static inline unsigned min_u(unsigned a, unsigned b)
{
    return a < b ? a : b;
}

static inline unsigned max_u(unsigned a, unsigned b)
{
    return a > b ? a : b;
}

static inline unsigned channel_math(math_op_t op, unsigned a, unsigned b, unsigned limit)
{
    switch (op) {
    case MATH_ADD:
        return min_u(a + b, limit);
    case MATH_SUB:
        return a - min_u(a, b);
    case MATH_RSUB:
        return b - min_u(a, b);
    case MATH_MIN:
        return min_u(a, b);
    case MATH_MAX:
        return max_u(a, b);
    case MATH_DIFFERENCE:
        return max_u(a, b) - min_u(a, b);
    default:
        return 0;
    }
}

static inline unsigned bitwise(math_op_t op, unsigned a, unsigned b)
{
    switch (op) {
    case MATH_AND:
        return a & b;
    case MATH_NAND:
        return ~(a & b);
    case MATH_OR:
        return a | b;
    case MATH_NOR:
        return ~(a | b);
    case MATH_XOR:
        return a ^ b;
    case MATH_XNOR:
        return ~(a ^ b);
    default:
        return 0;
    }
}

static inline unsigned read_rgb565(const uint8_t *pixel)
{
    return pixel[0] | (unsigned)pixel[1] << 8;
}

static inline void write_rgb565(uint8_t *pixel, uint16_t value)
{
    pixel[0] = value;
    pixel[1] = value >> 8;
}

#if defined(__GNUC__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
/* The descriptor can point into a byte array, even with halfword alignment. */
typedef uint16_t rgb565_word_t __attribute__((__may_alias__));

static inline uint16_t read_rgb565_aligned(const uint8_t *pixel)
{
    return *(const rgb565_word_t *)pixel;
}

static inline void write_rgb565_aligned(uint8_t *pixel, uint16_t value)
{
    *(rgb565_word_t *)pixel = value;
}
#endif

static inline unsigned rgb565_abs_difference(unsigned a, unsigned b)
{
    const int difference = (int)a - (int)b;
    return (unsigned)(difference < 0 ? -difference : difference);
}

static inline unsigned rgb565_math(math_op_t op, unsigned a, unsigned b)
{
    if (op == MATH_DIFFERENCE) {
        const unsigned r = rgb565_abs_difference(a >> 11, b >> 11);
        const unsigned g = rgb565_abs_difference((a >> 5) & 63, (b >> 5) & 63);
        const unsigned blue = rgb565_abs_difference(a & 31, b & 31);
        return (r << 11) | (g << 5) | blue;
    }
    unsigned r = channel_math(op, a >> 11, b >> 11, 31);
    unsigned g = channel_math(op, (a >> 5) & 63, (b >> 5) & 63, 63);
    unsigned blue = channel_math(op, a & 31, b & 31, 31);
    return (r << 11) | (g << 5) | blue;
}

#if defined(__XTENSA__) && defined(__GNUC__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
/* Each channel shares the same fixed bit position in both input words.
 * Saturation and difference can use the channel's shifted limit directly. */
static inline unsigned rgb565_packed_math(math_op_t op, unsigned a, unsigned b)
{
    if (op == MATH_ADD) {
        const unsigned red_blue_sum = (a & 0xf81fu) + (b & 0xf81fu);
        const unsigned carry = red_blue_sum & 0x10020u;
        // Each carry fills the five bits below it when its channel overflows.
        const unsigned red_blue = (red_blue_sum | (carry - (carry >> 5))) & 0xf81fu;
        const unsigned green = channel_math(op, a & 0x07e0u, b & 0x07e0u, 0x07e0u);
        return red_blue | green;
    }
    if (op == MATH_MIN || op == MATH_MAX) {
        // The full pixel comparison orders the high red field even when the low bits differ.
        const unsigned red = channel_math(op, a, b, 0) & ~0x7ffu;
        return red |
               channel_math(op, a & 0x07e0u, b & 0x07e0u, 0x07e0u) |
               channel_math(op, a & 0x001fu, b & 0x001fu, 0x001fu);
    }
    if (op == MATH_DIFFERENCE) {
        return rgb565_abs_difference(a & 0xf800, b & 0xf800) |
               rgb565_abs_difference(a & 0x07e0, b & 0x07e0) |
               rgb565_abs_difference(a & 0x001f, b & 0x001f);
    }
    return channel_math(op, a & 0xf800, b & 0xf800, 0xf800) |
           channel_math(op, a & 0x07e0, b & 0x07e0, 0x07e0) |
           channel_math(op, a & 0x001f, b & 0x001f, 0x001f);
}

/* Packed in-place arithmetic needs only two pixel streams. Keep the loop
 * separate so Xtensa does not spill descriptor and row addressing registers. */
static __attribute__((noinline)) void rgb565_in_place(math_op_t op, rgb565_word_t *left,
                                                      const rgb565_word_t *right, size_t pixels)
{
#define RGB565_IN_PLACE_CASE(OP)                                  \
    case OP:                                                      \
        for (size_t i = 0; i < pixels; ++i) {                      \
            left[i] = (uint16_t)rgb565_packed_math(OP, left[i], right[i]); \
        }                                                         \
        break
    switch (op) {
        RGB565_IN_PLACE_CASE(MATH_ADD);
        RGB565_IN_PLACE_CASE(MATH_SUB);
        RGB565_IN_PLACE_CASE(MATH_RSUB);
        RGB565_IN_PLACE_CASE(MATH_MIN);
        RGB565_IN_PLACE_CASE(MATH_MAX);
        RGB565_IN_PLACE_CASE(MATH_DIFFERENCE);
    default:
        break;
    }
#undef RGB565_IN_PLACE_CASE
}
#endif

static void pointwise_aligned_span(math_op_t op, bool rgb565_arithmetic,
                                   const uint8_t *left, const uint8_t *right,
                                   uint8_t *out, size_t size, evl_pointwise_blocks_fn *run_blocks)
{
    const size_t vector_bytes = size & ~(size_t)15;
    run_blocks(left, right, out, vector_bytes);
    if (rgb565_arithmetic) {
        for (size_t i = vector_bytes; i < size; i += 2) {
            unsigned pixel = rgb565_math(op, read_rgb565(left + i), read_rgb565(right + i));
            write_rgb565(out + i, pixel);
        }
        return;
    }
    for (size_t i = vector_bytes; i < size; ++i) {
        out[i] = op <= MATH_XNOR ? bitwise(op, left[i], right[i]) : channel_math(op, left[i], right[i], 255);
    }
}

bool evl_image_pointwise_aligned(math_op_t op, const esp_vision_libs_image_view_t *source,
                                 const esp_vision_libs_image_view_t *other,
                                 esp_vision_libs_image_buffer_t *destination,
                                 evl_pointwise_blocks_fn *run_blocks)
{
    const uint8_t *left = source->data;
    const uint8_t *right = other->data;
    uint8_t *out = destination->data;
    const size_t row_bytes = evl_image_row_bytes(source->width, source->format);
    if (((uintptr_t)left | (uintptr_t)right | (uintptr_t)out) & 15) {
        return false;
    }

    const bool rgb565_arithmetic = op > MATH_XNOR && source->format == ESP_VISION_LIBS_RGB565_LE;
    // Independent pixels can traverse tightly packed rows as one span.
    if (source->stride_bytes == row_bytes && other->stride_bytes == row_bytes &&
            destination->stride_bytes == row_bytes) {
        const size_t bytes = row_bytes * source->height;
        if (bytes < 16) {
            return false;
        }
        pointwise_aligned_span(op, rgb565_arithmetic, left, right, out, bytes, run_blocks);
        return true;
    }

    // Preserve row padding and handle the remainder within each visible row.
    if (row_bytes < 16 || ((source->stride_bytes | other->stride_bytes | destination->stride_bytes) & 15)) {
        return false;
    }
    for (uint32_t y = 0; y < source->height; ++y) {
        pointwise_aligned_span(op, rgb565_arithmetic, left + (size_t)y * source->stride_bytes,
                               right + (size_t)y * other->stride_bytes,
                               out + (size_t)y * destination->stride_bytes, row_bytes, run_blocks);
    }
    return true;
}

/* Specialize each full-image loop at dispatch so no operation switch is needed per pixel. */
#define POINTWISE_ROWS(OP, OPERATION)                                                           \
    case OP:                                                                                    \
        for (uint32_t y = 0; y < source->height; ++y) {                                          \
            const uint8_t *left = src + (size_t)y * source->stride_bytes;                        \
            const uint8_t *right = rhs + (broadcast ? 0 : (size_t)y * other->stride_bytes);      \
            uint8_t *out = dst + (size_t)y * destination->stride_bytes;                         \
            for (size_t x = 0; x < row_bytes; x += pixel_step) {                                             \
                OPERATION;                                                                      \
                right += rhs_step;                                                              \
            }                                                                                   \
        }                                                                                       \
        break

#define BITWISE_ROWS(OP) POINTWISE_ROWS(OP, out[x] = bitwise(OP, left[x], *right))
#define GRAY_MATH_ROWS(OP) POINTWISE_ROWS(OP, out[x] = channel_math(OP, left[x], *right, 255))
#define RGB565_MATH_ROWS(OP, READ, WRITE)                                                      \
    POINTWISE_ROWS(OP, WRITE(out + x, rgb565_math(OP, READ(left + x), READ(right))))

#define RGB565_MATH_DISPATCH(READ, WRITE)                                                       \
    switch (op) {                                                                               \
        RGB565_MATH_ROWS(MATH_ADD, READ, WRITE);                                                 \
        RGB565_MATH_ROWS(MATH_SUB, READ, WRITE);                                                 \
        RGB565_MATH_ROWS(MATH_RSUB, READ, WRITE);                                                \
        RGB565_MATH_ROWS(MATH_MIN, READ, WRITE);                                                 \
        RGB565_MATH_ROWS(MATH_MAX, READ, WRITE);                                                 \
        RGB565_MATH_ROWS(MATH_DIFFERENCE, READ, WRITE);                                          \
    default:                                                                                     \
        break;                                                                                   \
    }

void evl_image_pointwise_c(math_op_t op, const esp_vision_libs_image_view_t *source,
                           const esp_vision_libs_image_view_t *other, bool broadcast,
                           esp_vision_libs_image_buffer_t *destination)
{
    const uint8_t *src = source->data;
    const uint8_t *rhs = other->data;
    uint8_t *dst = destination->data;
    const size_t row_bytes = evl_image_row_bytes(source->width, source->format);
    const bool rgb565 = source->format == ESP_VISION_LIBS_RGB565_LE;

    if (op <= MATH_XNOR) {
        const size_t pixel_step = 1;
        const size_t rhs_step = broadcast ? 0 : pixel_step;
        switch (op) {
            BITWISE_ROWS(MATH_AND);
            BITWISE_ROWS(MATH_NAND);
            BITWISE_ROWS(MATH_OR);
            BITWISE_ROWS(MATH_NOR);
            BITWISE_ROWS(MATH_XOR);
            BITWISE_ROWS(MATH_XNOR);
        default:
            break;
        }
        return;
    }
    if (rgb565) {
        const size_t pixel_step = 2;
        const size_t rhs_step = broadcast ? 0 : pixel_step;
#if defined(__GNUC__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        if (!(((uintptr_t)src | (uintptr_t)rhs | (uintptr_t)dst | source->stride_bytes |
                other->stride_bytes | destination->stride_bytes) & 1)) {
#if defined(__XTENSA__)
            if (!broadcast && dst == src && source->stride_bytes == row_bytes &&
                    other->stride_bytes == row_bytes && destination->stride_bytes == row_bytes) {
                rgb565_in_place(op, (rgb565_word_t *)dst, (const rgb565_word_t *)rhs,
                                (size_t)source->width * source->height);
                return;
            }
#endif
            RGB565_MATH_DISPATCH(read_rgb565_aligned, write_rgb565_aligned);
            return;
        }
#endif
        RGB565_MATH_DISPATCH(read_rgb565, write_rgb565);
    } else {
        const size_t pixel_step = 1;
        const size_t rhs_step = broadcast ? 0 : pixel_step;
        switch (op) {
            GRAY_MATH_ROWS(MATH_ADD);
            GRAY_MATH_ROWS(MATH_SUB);
            GRAY_MATH_ROWS(MATH_RSUB);
            GRAY_MATH_ROWS(MATH_MIN);
            GRAY_MATH_ROWS(MATH_MAX);
            GRAY_MATH_ROWS(MATH_DIFFERENCE);
        default:
            break;
        }
    }
}

#undef RGB565_MATH_DISPATCH
#undef RGB565_MATH_ROWS
#undef GRAY_MATH_ROWS
#undef BITWISE_ROWS
#undef POINTWISE_ROWS

#if defined(ESP_VISION_LIBS_XTENSA_PIE_PIXEL)
extern evl_pointwise_blocks_fn evl_s3_rgb565_add, evl_s3_rgb565_sub, evl_s3_rgb565_rsub;
extern evl_pointwise_blocks_fn evl_s3_rgb565_min, evl_s3_rgb565_max, evl_s3_rgb565_difference;

static bool s3_rgb565_pointwise(math_op_t op, const esp_vision_libs_image_view_t *source,
                                const esp_vision_libs_image_view_t *other, esp_vision_libs_image_buffer_t *destination)
{
    if (source->format != ESP_VISION_LIBS_RGB565_LE || op < MATH_ADD || op > MATH_DIFFERENCE ||
            !evl_xtensa_pie_task_allowed()) {
        return false;
    }
    static evl_pointwise_blocks_fn *const operations[] = {
        [MATH_ADD - MATH_ADD] = evl_s3_rgb565_add,
        [MATH_SUB - MATH_ADD] = evl_s3_rgb565_sub,
        [MATH_RSUB - MATH_ADD] = evl_s3_rgb565_rsub,
        [MATH_MIN - MATH_ADD] = evl_s3_rgb565_min,
        [MATH_MAX - MATH_ADD] = evl_s3_rgb565_max,
        [MATH_DIFFERENCE - MATH_ADD] = evl_s3_rgb565_difference,
    };
    return evl_image_pointwise_aligned(op, source, other, destination, operations[op - MATH_ADD]);
}
#endif

#if defined(ESP_VISION_LIBS_XTENSA_PIE_BITWISE)
// A subview may miss 16-byte CP3 alignment but still permit halfword
// access. Flatten only tight rows and never touch a padding byte.
static bool s3_bitwise_halfwords(math_op_t op, const esp_vision_libs_image_view_t *source,
                                 const esp_vision_libs_image_view_t *other,
                                 esp_vision_libs_image_buffer_t *destination)
{
    const size_t pitch = source->stride_bytes;
    if (op > MATH_XNOR || pitch != other->stride_bytes || pitch != destination->stride_bytes ||
            pitch != evl_image_row_bytes(source->width, source->format) ||
            (((uintptr_t)source->data | (uintptr_t)other->data | (uintptr_t)destination->data | pitch) & 1U)) {
        return false;
    }
    const rgb565_word_t *left = source->data;
    const rgb565_word_t *right = other->data;
    rgb565_word_t *out = destination->data;
    const size_t count = pitch / 2 * source->height;
#define S3_HALFWORDS(OP)                                        \
    case OP:                                                    \
        for (size_t i = 0; i < count; ++i) {                    \
            out[i] = (uint16_t)bitwise(OP, left[i], right[i]);  \
        }                                                       \
        return true
    switch (op) {
        S3_HALFWORDS(MATH_AND);
        S3_HALFWORDS(MATH_NAND);
        S3_HALFWORDS(MATH_OR);
        S3_HALFWORDS(MATH_NOR);
        S3_HALFWORDS(MATH_XOR);
        S3_HALFWORDS(MATH_XNOR);
    default:
        return false;
    }
#undef S3_HALFWORDS
}
#endif

static void pointwise_poll(uint64_t *last_yield)
{
    if (evl_port_now_us() - *last_yield >= UINT64_C(10000)) {
        evl_port_yield();
        *last_yield = evl_port_now_us();
    }
}

/* The operand has either the same geometry or one broadcast pixel. */
static void pointwise_masked(math_op_t op, const esp_vision_libs_image_view_t *source,
                             const esp_vision_libs_image_view_t *other,
                             const esp_vision_libs_image_view_t *mask, bool broadcast,
                             esp_vision_libs_image_buffer_t *destination)
{
    const bool in_place = source->data == destination->data;
    const bool rgb565 = source->format == ESP_VISION_LIBS_RGB565_LE;
    uint64_t last_yield = evl_port_now_us();
    for (uint32_t y = 0; y < source->height; ++y) {
        for (uint32_t x = 0; x < source->width; ++x) {
            if (!evl_image_mask_pixel(mask, x, y)) {
                if (!in_place) {
                    evl_image_write_native(destination, x, y, evl_image_read_native(source, x, y));
                }
                continue;
            }
            unsigned left = evl_image_read_native(source, x, y);
            const unsigned right = evl_image_read_native(other, broadcast ? 0 : x, broadcast ? 0 : y);
            if (op <= MATH_XNOR) {
                left = bitwise(op, left, right);
            } else {
                left = rgb565 ? rgb565_math(op, left, right) : channel_math(op, left, right, UINT8_MAX);
            }
            evl_image_write_native(destination, x, y, left);
        }
        pointwise_poll(&last_yield);
    }
}

esp_vision_libs_status_t evl_image_pointwise_math(
    esp_vision_libs_context_t context, math_op_t op, const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand, const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    const esp_vision_libs_transform_config_t *c = &config->transform;
    const esp_vision_libs_image_view_t *other = operand->image;
    if (op == MATH_DRAW || !other || source->format != other->format ||
            (source->format != ESP_VISION_LIBS_GRAY8 && source->format != ESP_VISION_LIBS_RGB565_LE) ||
            config->x || config->y || c->mirror_x || c->mirror_y || c->transpose ||
            c->color_palette || c->alpha_palette || c->rgb_channel != -1 || c->alpha != 255 ||
            c->extract_channel_first || c->apply_palette_first || c->center ||
            c->x_scale != 1 || c->y_scale != 1 || c->interpolation != ESP_VISION_LIBS_NEAREST) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }

    const esp_vision_libs_rect_t *roi = config->source_roi;
    if (roi && (roi->x || roi->y || (uint32_t)roi->width != other->width || (uint32_t)roi->height != other->height)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const bool broadcast = c->aspect == ESP_VISION_LIBS_ASPECT_IGNORE && other->width == 1 && other->height == 1;
    if ((!broadcast && (c->aspect != ESP_VISION_LIBS_ASPECT_EXPLICIT ||
                        other->width != source->width || other->height != source->height)) ||
            (broadcast && source->format == ESP_VISION_LIBS_RGB565_LE && op <= MATH_XNOR)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }

    esp_vision_libs_status_t status = context ? evl_context_enter(context) : ESP_VISION_LIBS_OK;
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!evl_image_capacity(destination)) {
        status = ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    } else if (context && evl_context_overlaps(context, destination->data, destination->capacity_bytes)) {
        status = ESP_VISION_LIBS_INVALID_ARGUMENT;
    } else if (c->mask) {
        pointwise_masked(op, source, other, c->mask, broadcast, destination);
    } else {
        bool accelerated = false;
#if defined(ESP_VISION_LIBS_RISCV_PIE)
#if defined(CONFIG_IDF_TARGET_ESP32P4)
        accelerated = evl_pie_pointwise(op, source, other, destination);
#else
        accelerated = !broadcast && evl_pie_pointwise(op, source, other, destination);
#endif
#endif
#if defined(ESP_VISION_LIBS_XTENSA_PIE_BITWISE) || defined(ESP_VISION_LIBS_XTENSA_PIE_PIXEL)
        if (!broadcast && (source->height != 1 || source->width >= 8)) {
            const bool aligned = !(((uintptr_t)source->data | (uintptr_t)other->data |
                                    (uintptr_t)destination->data) & 15U);
#if defined(ESP_VISION_LIBS_XTENSA_PIE_BITWISE)
            if (op <= MATH_XNOR) {
                accelerated = (aligned && evl_xtensa_pie_bitwise(op, source, other, destination)) ||
                              s3_bitwise_halfwords(op, source, other, destination);
            }
#endif
#if defined(ESP_VISION_LIBS_XTENSA_PIE_PIXEL)
            if (aligned && op >= MATH_ADD && op <= MATH_DIFFERENCE) {
                accelerated = s3_rgb565_pointwise(op, source, other, destination);
            }
#endif
        }
#endif
        if (!accelerated) {
            evl_image_pointwise_c(op, source, other, broadcast, destination);
        }
    }
    if (context) {
        evl_context_leave(context);
    }
    return status;
}

static void gray_threshold_row(const uint8_t *pixels, uint8_t *out, uint32_t width,
                               unsigned low, unsigned span, bool invert)
{
    const size_t bytes = width / 8;
    const unsigned tail = width % 8;
    const unsigned flip = invert ? UINT8_MAX : 0;
    for (size_t x = 0; x < bytes; ++x, pixels += 8) {
        unsigned packed = 0;
        for (unsigned bit = 0; bit < 8; ++bit) {
            packed |= ((unsigned)pixels[bit] - low <= span) << bit;
        }
        out[x] = packed ^ flip;
    }
    if (tail) {
        const unsigned mask = (1U << tail) - 1;
        unsigned packed = 0;
        for (unsigned bit = 0; bit < tail; ++bit) {
            packed |= ((unsigned)pixels[bit] - low <= span) << bit;
        }
        out[bytes] = (out[bytes] & ~mask) | ((packed ^ flip) & mask);
    }
}

static bool threshold_matches(const esp_vision_libs_thresholds_t *thresholds, const int pixel[3])
{
    for (size_t i = 0; i < thresholds->count; ++i) {
        const esp_vision_libs_threshold_t *item = &thresholds->items[i];
        const bool inside = item->low[0] <= pixel[0] && pixel[0] <= item->high[0] &&
                            item->low[1] <= pixel[1] && pixel[1] <= item->high[1] &&
                            item->low[2] <= pixel[2] && pixel[2] <= item->high[2];
        if (inside != thresholds->invert) {
            return true;
        }
    }
    return false;
}

static void threshold_row(const uint8_t *pixels, uint8_t *out, uint32_t width, bool rgb565,
                          const esp_vision_libs_thresholds_t *thresholds)
{
    for (size_t x = 0; x < width; x += 8) {
        const unsigned bits = min_u(width - x, 8);
        const unsigned mask = (1U << bits) - 1;
        unsigned packed = 0;
        for (unsigned bit = 0; bit < bits; ++bit) {
            int pixel[3] = {0};
            if (rgb565) {
                evl_image_backend_rgb565_lab(read_rgb565(pixels), pixel);
                pixels += 2;
            } else {
                pixel[0] = *pixels++;
            }
            packed |= threshold_matches(thresholds, pixel) << bit;
        }
        out[x / 8] = bits == 8 ? packed : (out[x / 8] & ~mask) | packed;
    }
}

static void gray_threshold_table(const esp_vision_libs_thresholds_t *thresholds, uint8_t lut[256])
{
    memset(lut, thresholds->invert, 256);
    if (thresholds->invert) {
        // An OR of inverted intervals is the complement of their intersection.
        unsigned low = 0;
        unsigned high = UINT8_MAX;
        for (size_t i = 0; i < thresholds->count; ++i) {
            low = max_u(low, thresholds->items[i].low[0]);
            high = min_u(high, thresholds->items[i].high[0]);
        }
        if (low <= high) {
            memset(lut + low, 0, high - low + 1);
        }
    } else {
        for (size_t i = 0; i < thresholds->count; ++i) {
            const unsigned low = thresholds->items[i].low[0];
            const unsigned high = thresholds->items[i].high[0];
            if (low <= high) {
                memset(lut + low, 1, high - low + 1);
            }
        }
    }
}

static void gray_threshold_lookup(
    const esp_vision_libs_image_view_t *source, esp_vision_libs_image_buffer_t *destination,
    const esp_vision_libs_thresholds_t *thresholds)
{
    uint8_t lut[256];
    gray_threshold_table(thresholds, lut);

    const size_t bytes = source->width / 8;
    const unsigned tail = source->width % 8;
    const unsigned mask = (1U << tail) - 1;
    for (uint32_t y = 0; y < source->height; ++y) {
        const uint8_t *pixels = (const uint8_t *)source->data + (size_t)y * source->stride_bytes;
        uint8_t *out = (uint8_t *)destination->data + (size_t)y * destination->stride_bytes;
        for (size_t x = 0; x < bytes; ++x, pixels += 8) {
            unsigned packed = 0;
            for (unsigned bit = 0; bit < 8; ++bit) {
                packed |= (unsigned)lut[pixels[bit]] << bit;
            }
            out[x] = packed;
        }
        if (tail) {
            unsigned packed = 0;
            for (unsigned bit = 0; bit < tail; ++bit) {
                packed |= (unsigned)lut[pixels[bit]] << bit;
            }
            out[bytes] = (out[bytes] & ~mask) | packed;
        }
    }
}

static void binary_same_format_rows(const esp_vision_libs_image_view_t *source,
                                    const esp_vision_libs_rect_t *roi,
                                    const esp_vision_libs_binary_config_t *config,
                                    esp_vision_libs_image_buffer_t *destination)
{
    const uint32_t x0 = roi ? (uint32_t)roi->x : 0, y0 = roi ? (uint32_t)roi->y : 0;
    const uint32_t width = roi ? (uint32_t)roi->width : source->width;
    const uint32_t height = roi ? (uint32_t)roi->height : source->height;
    const bool partial = width != source->width || height != source->height;
    const bool separate = source->data != destination->data;
    const bool use_lookup = source->format == ESP_VISION_LIBS_GRAY8 && !config->mask &&
                            (size_t)width * height >= 256;
    if (separate && partial) {
        evl_image_copy_rows(source, 0, 0, destination);
    }
    uint64_t last_yield = evl_port_now_us();
    if (use_lookup) {
#if defined(ESP_VISION_LIBS_RISCV_PIE_THRESHOLD) && defined(CONFIG_IDF_TARGET_ESP32P4)
        const esp_vision_libs_threshold_t *range = config->thresholds.items;
        const bool vector = !config->zero && config->thresholds.count == 1 &&
                            range->low[0] <= range->high[0] && width >= 64 && evl_pie_task_allowed();
#endif
        uint8_t lut[256];
        gray_threshold_table(&config->thresholds, lut);
        for (unsigned value = 0; value <= UINT8_MAX; ++value) {
            lut[value] = config->zero ? (lut[value] ? 0 : value) : (lut[value] ? UINT8_MAX : 0);
        }
        for (uint32_t y = y0; y < y0 + height; ++y) {
            const uint8_t *in = (const uint8_t *)source->data + (size_t)y * source->stride_bytes + x0;
            uint8_t *out = (uint8_t *)destination->data + (size_t)y * destination->stride_bytes + x0;
            uint32_t x = 0;
#if defined(ESP_VISION_LIBS_RISCV_PIE_THRESHOLD) && defined(CONFIG_IDF_TARGET_ESP32P4)
            /* Odd row strides shift both pointers. Peel only when the
             * same prefix aligns loads and stores, including in-place. */
            if (vector && !(((uintptr_t)in ^ (uintptr_t)out) & 15U)) {
                const unsigned prefix = (16U - ((uintptr_t)in & 15U)) & 15U;
                for (; x < prefix; ++x) {
                    out[x] = lut[in[x]];
                }
                const unsigned span = (width - prefix) & ~15U;
                evl_pie_threshold_gray8(in + prefix, out + prefix, span, range->low[0], range->high[0],
                                        config->thresholds.invert);
                x += span;
            }
#endif
            for (; x < width; ++x) {
                out[x] = lut[in[x]];
            }
            pointwise_poll(&last_yield);
        }
        return;
    }
    const bool rgb565 = source->format == ESP_VISION_LIBS_RGB565_LE;
    const unsigned white = rgb565 ? UINT16_MAX : (source->format == ESP_VISION_LIBS_GRAY8 ? UINT8_MAX : 1);
    const bool copy_unchanged = separate && !partial;
    for (uint32_t y = y0; y < y0 + height; ++y) {
        for (uint32_t x = x0; x < x0 + width; ++x) {
            const bool selected = !config->mask || evl_image_mask_pixel(config->mask, x, y);
            if (!selected && !copy_unchanged) {
                continue;
            }
            const uint32_t value = evl_image_read_native(source, x, y);
            if (!selected) {
                evl_image_write_native(destination, x, y, value);
                continue;
            }
            int pixel[3] = {(int)value, 0, 0};
            if (rgb565) {
                evl_image_backend_rgb565_lab(value, pixel);
            }
            const bool match = threshold_matches(&config->thresholds, pixel);
            if (!config->zero || match || copy_unchanged) {
                const uint32_t result = config->zero ? (match ? 0 : value) : (match ? white : 0);
                evl_image_write_native(destination, x, y, result);
            }
        }
        pointwise_poll(&last_yield);
    }
}

static esp_vision_libs_status_t binary_same_format(
    esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *source, const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_binary_config_t *config, esp_vision_libs_image_buffer_t *destination)
{
    const esp_vision_libs_thresholds_t *thresholds = &config->thresholds;
    if (source->width != destination->width || source->height != destination->height ||
            evl_image_pair(source, roi, destination, config, sizeof(*config), config->mask, true) != ESP_VISION_LIBS_OK ||
            evl_image_readonly_alias(destination, thresholds->items, thresholds->count * sizeof(*thresholds->items)) ||
            !evl_image_thresholds_valid(thresholds, source->format)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = context ? evl_context_enter(context) : ESP_VISION_LIBS_OK;
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!evl_image_capacity(destination)) {
        status = ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    } else if (context && (evl_context_overlaps(context, source->data, source->size_bytes) ||
                           evl_context_overlaps(context, destination->data, destination->capacity_bytes) ||
                           (config->mask && evl_context_overlaps(context, config->mask->data, config->mask->size_bytes)))) {
        status = ESP_VISION_LIBS_INVALID_ARGUMENT;
    } else {
        binary_same_format_rows(source, roi, config, destination);
    }
    if (context) {
        evl_context_leave(context);
    }
    return status;
}

#if defined(ESP_VISION_LIBS_XTENSA_PIE_PIXEL) || \
    (defined(ESP_VISION_LIBS_RISCV_PIE_THRESHOLD) && defined(CONFIG_IDF_TARGET_ESP32S31))
// With a tight odd stride, most rows start between vector boundaries.
// Peel 1..15 pixels, then shift the packed bytes in place to join the
// prefix. Each store follows the corresponding reads even for compaction.
// The caller guarantees at least 64 pixels and an unaligned row start.
static void pack_shifted_row(const uint8_t *pixels, uint8_t *out, size_t width,
                             const uint32_t *bounds, unsigned low, unsigned span, bool invert)
{
    const unsigned prefix = (-(uintptr_t)pixels) & 15U;
    const unsigned shift = prefix & 7U;
    const size_t vector_pixels = (width - prefix) & ~(size_t)15;
    unsigned carry = 0;
    for (unsigned i = 0; i < prefix; ++i) {
        carry |= (((unsigned)pixels[i] - low <= span) ^ invert) << i;
    }
    if (prefix >= 8) {
        *out++ = (uint8_t)carry;
        carry >>= 8;
    }

#if defined(ESP_VISION_LIBS_XTENSA_PIE_PIXEL)
    evl_s3_threshold_gray1_blocks(pixels + prefix, out, vector_pixels, bounds, invert ? 0 : UINT16_MAX);
#else
    (void)bounds;
    evl_pie_threshold_blocks(pixels + prefix, out, vector_pixels, low, low + span, invert);
#endif
    if (shift) {
        for (size_t i = 0; i < vector_pixels / 8; ++i) {
            const unsigned bits = carry | ((unsigned)out[i] << shift);
            out[i] = (uint8_t)bits;
            carry = bits >> 8;
        }
    }
    out += vector_pixels / 8;
    pixels += prefix + vector_pixels;

    // At most 7 carried bits plus 15 scalar pixels. The vector stores
    // stopped before the final partial byte, so its unused bits are intact.
    unsigned bits = shift;
    for (size_t i = 0; i < width - prefix - vector_pixels; ++i) {
        carry |= (((unsigned)pixels[i] - low <= span) ^ invert) << bits;
        ++bits;
    }
    while (bits >= 8) {
        *out++ = (uint8_t)carry;
        carry >>= 8;
        bits -= 8;
    }
    if (bits) {
        *out = (*out & ~((1U << bits) - 1)) | carry;
    }
}
#endif

esp_vision_libs_status_t evl_image_pointwise_binary(
    esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_binary_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (source->format == destination->format && source->format <= ESP_VISION_LIBS_RGB565_LE) {
        return binary_same_format(context, source, roi, config, destination);
    }
    const bool rgb565 = source->format == ESP_VISION_LIBS_RGB565_LE;
    if ((!rgb565 && source->format != ESP_VISION_LIBS_GRAY8) ||
            destination->format != ESP_VISION_LIBS_GRAY1 || roi || config->mask || config->zero) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const esp_vision_libs_thresholds_t *thresholds = &config->thresholds;
    const bool same_base = source->data == destination->data;
    // Each output byte is written after reading its corresponding input
    // pixels. With nonincreasing strides, every output row starts no later
    // than its source row and cannot overwrite unread pixels or later rows.
    const bool can_compact = same_base && destination->stride_bytes <= source->stride_bytes;
    if (source->width != destination->width || source->height != destination->height ||
            evl_image_pair_validate(source, NULL, destination, config, sizeof(*config), NULL, can_compact) != ESP_VISION_LIBS_OK ||
            evl_image_readonly_alias(destination, thresholds->items, thresholds->count * sizeof(*thresholds->items)) ||
            !evl_image_thresholds_valid(thresholds, source->format)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }

    esp_vision_libs_status_t status = context ? evl_context_enter(context) : ESP_VISION_LIBS_OK;
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!evl_image_capacity(destination)) {
        status = ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    } else if (context && evl_context_overlaps(context, destination->data, destination->capacity_bytes)) {
        status = ESP_VISION_LIBS_INVALID_ARGUMENT;
    } else if (!rgb565 && thresholds->count > 1 && (size_t)source->width * source->height >= 1024) {
        // Amortize the lookup table initialization over larger images.
        gray_threshold_lookup(source, destination, thresholds);
    } else {
        const esp_vision_libs_threshold_t *item = thresholds->items;
        const bool single_gray = !rgb565 && thresholds->count == 1 && item->low[0] <= item->high[0];
#if defined(ESP_VISION_LIBS_RISCV_PIE_THRESHOLD)
        const size_t vector_width = source->width & ~(size_t)15;
        bool pie_layout = !same_base;
#if defined(ESP_VISION_LIBS_RISCV_PIE_THRESHOLD_INPLACE)
        // The row kernel loads all 16 input pixels before writing two bytes.
        // With a compacting stride the stores cannot reach the next input.
        pie_layout |= can_compact;
#endif
        const bool use_pie = single_gray && pie_layout && vector_width && evl_pie_task_allowed();
#elif defined(ESP_VISION_LIBS_XTENSA_PIE_PIXEL)
        const size_t vector_width = source->width & ~(size_t)15;
        const bool aligned_base = !((uintptr_t)source->data & 15U);
        const bool use_pie = single_gray && vector_width && (aligned_base || (source->stride_bytes & 15U)) &&
                             evl_xtensa_pie_task_allowed();
        _Alignas(16) uint32_t bounds[8];
        if (use_pie) {
            const uint32_t low = (item->low[0] ^ 128U) * UINT32_C(0x01010101);
            const uint32_t high = (item->high[0] ^ 128U) * UINT32_C(0x01010101);
            for (size_t i = 0; i < 4; ++i) {
                bounds[i] = low;
                bounds[4 + i] = high;
            }
        }
#endif
        for (uint32_t y = 0; y < source->height; ++y) {
            const uint8_t *pixels = (const uint8_t *)source->data + (size_t)y * source->stride_bytes;
            uint8_t *out = (uint8_t *)destination->data + (size_t)y * destination->stride_bytes;
            if (single_gray) {
                size_t vector_pixels = 0;
#if defined(ESP_VISION_LIBS_RISCV_PIE_THRESHOLD)
                if (use_pie && !((uintptr_t)pixels & 15)) {
                    vector_pixels = vector_width;
                    evl_pie_threshold_blocks(pixels, out, vector_pixels, item->low[0], item->high[0], thresholds->invert);
#if defined(CONFIG_IDF_TARGET_ESP32S31)
                } else if (use_pie && vector_width >= 64) {
                    pack_shifted_row(pixels, out, source->width, NULL, item->low[0],
                                     item->high[0] - item->low[0], thresholds->invert);
                    continue;
#endif
                }
#elif defined(ESP_VISION_LIBS_XTENSA_PIE_PIXEL)
                // Layout validation already restricts in-place writes to safe compaction.
                if (use_pie && !((uintptr_t)pixels & 15)) {
                    vector_pixels = vector_width;
                    evl_s3_threshold_gray1_blocks(pixels, out, vector_pixels, bounds,
                                                  thresholds->invert ? 0 : UINT16_MAX);
                } else if (use_pie && aligned_base && vector_width >= 64) {
                    pack_shifted_row(pixels, out, source->width, bounds, item->low[0],
                                     item->high[0] - item->low[0], thresholds->invert);
                    continue;
                }
#endif
                gray_threshold_row(pixels + vector_pixels, out + vector_pixels / 8, source->width - vector_pixels,
                                   item->low[0], item->high[0] - item->low[0], thresholds->invert);
            } else {
                threshold_row(pixels, out, source->width, rgb565, thresholds);
            }
        }
    }
    if (context) {
        evl_context_leave(context);
    }
    return status;
}
