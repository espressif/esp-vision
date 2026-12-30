/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_fill.h"
#include "image_backend.h"
#include "evl_image_internal.h"
#if defined(ESP_VISION_LIBS_RISCV_PIE_DRAW_FILL)
#include "sdkconfig.h"
#endif

#if defined(ESP_VISION_LIBS_RISCV_PIE_DRAW_FILL)
void evl_pie_fill_bytes(uint8_t *out, size_t bytes, uint32_t word);
#endif

void evl_native_draw_string_bytes(image_t *, int, int, const char *, size_t, int, float, int, int, bool, int, bool, bool, int, bool, bool);
/* The fallback visits only the visible canvas. Coordinates and marker sizes
 * may exceed native rasterizer ranges without creating circumference-sized work. */
static void scan_line(image_t *image, double x0, double y0, double x1, double y1, int color, uint32_t thickness)
{
    double half = thickness * 0.5, dx = x1 - x0, dy = y1 - y0, length2 = dx * dx + dy * dy;
    double left = fmax(0, fmin(x0, x1) - half), right = fmin(image->w - 1, fmax(x0, x1) + half);
    double top = fmax(0, fmin(y0, y1) - half), bottom = fmin(image->h - 1, fmax(y0, y1) + half);
    if (left > right || top > bottom) {
        return;
    }
    for (int y = (int)ceil(top); y <= bottom; y++) {
        evl_native_poll();
        for (int x = (int)ceil(left); x <= right; x++) {
            double t = length2 ? ((x - x0) * dx + (y - y0) * dy) / length2 : 0;
            t = fmax(0, fmin(1, t));
            double ex = x - (x0 + t * dx), ey = y - (y0 + t * dy);
            if (ex * ex + ey * ey <= half * half) {
                imlib_set_pixel(image, x, y, color);
            }
        }
    }
}
static double ellipse_distance(double x, double y, double a, double b)
{
    x = fabs(x);
    y = fabs(y);
    if (a < b) {
        double temporary = a;
        a = b;
        b = temporary;
        temporary = x;
        x = y;
        y = temporary;
    }
    if (b == 0) {
        return hypot(fmax(x - a, 0), y);
    }
    if (a == b) {
        return fabs(hypot(x, y) - a);
    }
    double aa = a * a, bb = b * b;
    if (y == 0) {
        double difference = aa - bb;
        if (a * x >= difference) {
            return fabs(x - a);
        }
        double px = aa * x / difference, py = b * sqrt(fmax(0, 1 - px * px / aa));
        return hypot(px - x, py);
    }
    /* Monotone Lagrange multiplier equation for the nearest ellipse point. */
    double lower = -bb, upper = (x * x / aa + y * y / bb > 1) ? hypot(a * x, b * y) : 0;
    for (unsigned i = 0; i < 64; i++) {
        double middle = lower + (upper - lower) * 0.5;
        double u = a * x / (middle + aa), v = b * y / (middle + bb);
        if (u * u + v * v > 1) {
            lower = middle;
        } else {
            upper = middle;
        }
    }
    double t = lower + (upper - lower) * 0.5;
    return hypot(aa * x / (t + aa) - x, bb * y / (t + bb) - y);
}
static void scan_ellipse(image_t *image, int64_t cx, int64_t cy, double a, double b, double degrees, int color, uint32_t thickness, bool fill)
{
    double angle = fmod(degrees, 180) * 3.14159265358979323846 / 180, co = cos(angle), si = sin(angle), half = thickness * 0.5;
    double extent_x = hypot(a * co, b * si) + (fill ? 0 : half), extent_y = hypot(a * si, b * co) + (fill ? 0 : half);
    double left = fmax(0, cx - extent_x), right = fmin(image->w - 1, cx + extent_x);
    double top = fmax(0, cy - extent_y), bottom = fmin(image->h - 1, cy + extent_y);
    if (left > right || top > bottom) {
        return;
    }
    for (int y = (int)ceil(top); y <= bottom; y++) {
        evl_native_poll();
        for (int x = (int)ceil(left); x <= right; x++) {
            double dx = x - (double)cx, dy = y - (double)cy, u = co * dx + si * dy, v = -si * dx + co * dy;
            bool covered = fill && a > 0 && b > 0 ? (u / a) * (u / a) + (v / b) * (v / b) <= 1 : ellipse_distance(u, v, a, b) <= half;
            if (covered) {
                imlib_set_pixel(image, x, y, color);
            }
        }
    }
}
static void clipped_line(image_t *image, int64_t x0, int64_t y0, int64_t x1, int64_t y1, int color, uint32_t thickness)
{
    const bool inside = (uint64_t)x0 < (unsigned)image->w && (uint64_t)y0 < (unsigned)image->h &&
                        (uint64_t)x1 < (unsigned)image->w && (uint64_t)y1 < (unsigned)image->h;
    if (thickness > (uint32_t)IM_MAX(64, 4 * IM_MAX(image->w, image->h)) ||
            (thickness > 1 && !inside)) {
        scan_line(image, x0, y0, x1, y1, color, thickness);
        return;
    }
    if (inside) {
        /* Both endpoints fit line_t, and clipping leaves them unchanged. */
        imlib_draw_line(image, (int)x0, (int)y0, (int)x1, (int)y1, color, thickness);
        return;
    }
    /* Clip in double before constructing upstream's int16 line_t. */
    double a = x0, b = y0, dx = x1 - a, dy = y1 - b, lo = 0, hi = 1;
    double p[4] = {-dx, dx, -dy, dy}, q[4] = {a, image->w - 1 - a, b, image->h - 1 - b};
    for (int i = 0; i < 4; ++i) {
        if (p[i] == 0) {
            if (q[i] < 0) {
                scan_line(image, x0, y0, x1, y1, color, thickness);
                return;
            }
        } else {
            double t = q[i] / p[i];
            if (p[i] < 0) {
                if (t > hi) {
                    scan_line(image, x0, y0, x1, y1, color, thickness);
                    return;
                }
                if (t > lo) {
                    lo = t;
                }
            } else {
                if (t < lo) {
                    scan_line(image, x0, y0, x1, y1, color, thickness);
                    return;
                }
                if (t < hi) {
                    hi = t;
                }
            }
        }
    }
    imlib_draw_line(image, lround(a + lo * dx), lround(b + lo * dy), lround(a + hi * dx), lround(b + hi * dy), color, thickness);
}
/* Writes the visible span [start, end) of one caller-owned row. */
static void EVL_FILL_HOT fill_row(uint8_t *row, esp_vision_libs_pixel_format_t format, unsigned start, unsigned end,
                                  uint32_t color)
{
    if (format == ESP_VISION_LIBS_GRAY1) {
        const unsigned first = start / 8, last = (end - 1) / 8;
        uint8_t left = (uint8_t)(UINT8_MAX << (start % 8));
        const uint8_t right = UINT8_MAX >> (7 - (end - 1) % 8);
        if (first == last) {
            left &= right;
        } else {
            if (last - first > 1) {
                memset(row + first + 1, color ? 0xff : 0, last - first - 1);
            }
            row[last] = color ? row[last] | right : row[last] & ~right;
        }
        row[first] = color ? row[first] | left : row[first] & ~left;
    } else if (format == ESP_VISION_LIBS_GRAY8) {
        memset(row + start, color, end - start);
    } else {
        uint8_t *out = row + start * 2;
        unsigned pixels = end - start;
        const uint8_t low = (uint8_t)color, high = color >> 8;
        if (low == high) {
            memset(out, low, pixels * 2);
            return;
        }
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        /* Peel one pixel if the RGB565 row is halfword aligned. Full
         * 32-bit stores then write two pixels per iteration. */
        if (!((uintptr_t)out & 1)) {
            if ((uintptr_t)out & 2) {
                *out++ = low;
                *out++ = high;
                --pixels;
            }
            const uint32_t pair = color | (color << 16);
            for (; pixels >= 2; pixels -= 2, out += 4) {
                memcpy(__builtin_assume_aligned(out, 4), &pair, sizeof(pair));
            }
        }
#endif
        for (; pixels; --pixels) {
            *out++ = low;
            *out++ = high;
        }
    }
}

static uint32_t read_mask_bits(const uint8_t *row, esp_vision_libs_pixel_format_t format,
                               unsigned start, unsigned count)
{
    if (format == ESP_VISION_LIBS_GRAY1) {
        /* A binary row is padded to 32 bits, including its final word. */
        const uint8_t *bits = row + start / 8;
        return bits[0] | ((uint32_t)bits[1] << 8) | ((uint32_t)bits[2] << 16) | ((uint32_t)bits[3] << 24);
    }
    uint32_t bits = 0;
    if (format == ESP_VISION_LIBS_GRAY8) {
        const uint8_t *mask = row + start;
        unsigned i = 0;
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        // The high bit of each byte selects a pixel. Gather four such bits
        // into the top nibble without reading across the end of the mask.
        for (; i + 4 <= count; i += 4) {
            uint32_t word;
            memcpy(&word, mask + i, sizeof(word));
            bits |= (((word & UINT32_C(0x80808080)) * UINT32_C(0x00204081)) >> 28) << i;
        }
#endif
        for (; i < count; ++i) {
            bits |= (uint32_t)(mask[i] >> 7) << i;
        }
    } else {
        const uint8_t *mask = row + 2 * start;
        for (unsigned i = 0; i < count; ++i, mask += 2) {
            uint16_t pixel = mask[0] | ((uint16_t)mask[1] << 8);
            bits |= (uint32_t)COLOR_RGB565_TO_BINARY(pixel) << i;
        }
    }
    return bits;
}

static void fill_selected(uint8_t *row, esp_vision_libs_pixel_format_t format, unsigned start, unsigned count,
                          uint32_t selected, uint32_t color)
{
    const uint32_t visible = UINT32_MAX >> (32 - count);
    selected &= visible;
    if (!selected) {
        return;
    }
    if (selected == visible) {
        fill_row(row, format, start, start + count, color);
    } else if (format == ESP_VISION_LIBS_GRAY1) {
        uint8_t *out = row + start / 8;
        for (; selected; selected >>= 8, ++out) {
            const uint8_t bits = (uint8_t)selected;
            *out = color ? *out | bits : *out & ~bits;
        }
    } else if (format == ESP_VISION_LIBS_GRAY8) {
        uint8_t *out = row + start;
        for (; selected; selected &= selected - 1) {
            out[__builtin_ctz(selected)] = color;
        }
    } else {
        uint8_t *out = row + 2 * start;
        for (; selected; selected &= selected - 1) {
            const unsigned x = __builtin_ctz(selected);
            out[2 * x] = (uint8_t)color;
            out[2 * x + 1] = color >> 8;
        }
    }
}

static void clear_pixels(esp_vision_libs_image_buffer_t *destination, const esp_vision_libs_image_view_t *mask,
                         uint32_t color)
{
    uint8_t *row = destination->data;
    const size_t stride = destination->stride_bytes;
    const unsigned width = destination->width, height = destination->height;
    const esp_vision_libs_pixel_format_t format = destination->format;
    if (!mask) {
        for (unsigned y = 0; y < height; ++y) {
            fill_row(row + y * stride, format, 0, width, color);
        }
        return;
    }
    const uint8_t *mask_data = mask->data;
    const size_t mask_stride = mask->stride_bytes;
    const esp_vision_libs_pixel_format_t mask_format = mask->format;
    for (unsigned y = 0; y < height; ++y) {
        uint8_t *out = row + y * stride;
        const uint8_t *mask_row = mask_data + y * mask_stride;
        for (unsigned x = 0; x < width; x += 32) {
            const unsigned count = IM_MIN(32U, width - x);
            const uint32_t bits = read_mask_bits(mask_row, mask_format, x, count);
            fill_selected(out, format, x, count, bits, color);
        }
    }
}

static void apply_shape_mask(image_t *image, image_t *mask, esp_vision_libs_pixel_format_t format)
{
    const size_t stride = evl_image_row_bytes(image->w, format);
    const size_t mask_stride = evl_image_row_bytes(mask->w, ESP_VISION_LIBS_GRAY1);
    for (int y = 0; y < image->h; ++y) {
        uint8_t *row = image->data + y * stride;
        const uint8_t *keep = mask->data + y * mask_stride;
        for (unsigned x = 0; x < (unsigned)image->w; x += 32) {
            const unsigned count = IM_MIN(32U, (unsigned)image->w - x);
            const uint32_t bits = read_mask_bits(keep, ESP_VISION_LIBS_GRAY1, x, count);
            fill_selected(row, format, x, count, ~bits, 0);
        }
    }
}

static void EVL_FILL_HOT fill_rectangle(esp_vision_libs_image_buffer_t *image, const esp_vision_libs_rect_t *rect,
                                        uint32_t color)
{
    const int64_t right = (int64_t)rect->x + rect->width - 1;
    const int64_t bottom = (int64_t)rect->y + rect->height - 1;
    const int left = IM_MAX(rect->x, 0), top = IM_MAX(rect->y, 0);
    int x2 = IM_MIN(right, (int)image->width - 1);
    int y2 = IM_MIN(bottom, (int)image->height - 1);
    if (x2 >= left) {
#if defined(ESP_VISION_LIBS_RISCV_PIE_DRAW_FILL)
        const unsigned pixel_bytes = image->format == ESP_VISION_LIBS_RGB565_LE ? 2 : 1;
        unsigned bytes = (x2 + 1 - left) * pixel_bytes;
        const uint32_t word = pixel_bytes == 2 ? (uint16_t)color * UINT32_C(0x00010001) :
                              (uint8_t)color * UINT32_C(0x01010101);
        const bool pie = y2 >= top && image->format != ESP_VISION_LIBS_GRAY1 &&
                         bytes >= 64 && evl_pie_task_allowed();
#if CONFIG_IDF_TARGET_ESP32P4
        /* A tight full-width write has no row gaps. Peel once, or issue
         * one scalar fill for short rows. Decide PIE eligibility above
         * using the original row width, never the flattened size. */
        const uintptr_t base = (uintptr_t)image->data;
        if (y2 >= top && image->format != ESP_VISION_LIBS_GRAY1 && !left &&
                bytes == image->stride_bytes && (base & 15U) &&
                !(base & (pixel_bytes - 1U)) && (unsigned)(y2 - top + 1) <= INT32_MAX / bytes) {
            bytes *= (unsigned)(y2 - top + 1);
            x2 = (int)(bytes / pixel_bytes) - 1;
            y2 = top;
        }
        // When no row can use PIE, avoid repeating the vector and format
        // checks. An odd RGB565 base stays odd with an even stride.
        if (image->format != ESP_VISION_LIBS_GRAY1 &&
                (!pie || (pixel_bytes == 2 && (base & 1U) && !(image->stride_bytes & 1U)))) {
            for (int y = top; y <= y2; ++y) {
                uint8_t *out = (uint8_t *)image->data + (size_t)y * image->stride_bytes + left * pixel_bytes;
                if (pixel_bytes == 1) {
                    memset(out, color, bytes);
                    continue;
                }
                // Peel individual bytes, then write aligned pairs. Rotating
                // the repeated little-endian color preserves the byte phase.
                unsigned remaining = bytes;
                uint32_t pattern = word;
                while (remaining && ((uintptr_t)out & 3U)) {
                    *out++ = (uint8_t)pattern;
                    pattern = (pattern >> 8) | (pattern << 24);
                    --remaining;
                }
                for (; remaining >= 4; remaining -= 4, out += 4) {
                    memcpy(__builtin_assume_aligned(out, 4), &pattern, sizeof(pattern));
                }
                while (remaining) {
                    *out++ = (uint8_t)pattern;
                    pattern >>= 8;
                    --remaining;
                }
            }
            return;
        }
#endif
#endif
        for (int y = top; y <= y2; ++y) {
            uint8_t *row = (uint8_t *)image->data + (size_t)y * image->stride_bytes;
#if defined(ESP_VISION_LIBS_RISCV_PIE_DRAW_FILL)
            const size_t left_bytes = (size_t)left * pixel_bytes;
            unsigned prefix = 0;
#if CONFIG_IDF_TARGET_ESP32P4
            /* Peel whole pixels up to the first vector inside this span.
             * Recompute per row because a stride may change the alignment. */
            if (pie && !((uintptr_t)row & (pixel_bytes - 1U))) {
                prefix = (16U - (((uintptr_t)row + left_bytes) & 15U)) & 15U;
            }
#endif
            if (pie && !(((uintptr_t)row + left_bytes + prefix) & 15U)) {
                const unsigned vector_bytes = (bytes - prefix) & ~15U;
                if (prefix) {
                    fill_row(row, image->format, left, left + prefix / pixel_bytes, color);
                }
                evl_pie_fill_bytes(row + left_bytes + prefix, vector_bytes, word);
                const unsigned after = left + (prefix + vector_bytes) / pixel_bytes;
                if (after <= (unsigned)x2) {
                    fill_row(row, image->format, after, x2 + 1, color);
                }
                continue;
            }
#endif
            fill_row(row, image->format, left, x2 + 1, color);
        }
    }
}

esp_vision_libs_status_t EVL_FILL_HOT evl_image_backend_fill_locked(esp_vision_libs_image_buffer_t *image,
                                                                    const esp_vision_libs_rect_t *rect, uint32_t pixel)
{
    /* Keep the usual context -> imlib lock order and busy result. The
     * bounded stores below cannot allocate or unwind through imlib. */
    if (!evl_imlib_try_lock()) {
        return ESP_VISION_LIBS_BUSY;
    }
    const esp_vision_libs_rect_t full = {0, 0, image->width, image->height};
    fill_rectangle(image, rect ? rect : &full, pixel);
    evl_imlib_unlock();
    return ESP_VISION_LIBS_OK;
}

static void rectangle(image_t *image, const esp_vision_libs_rect_t *r, int color, uint32_t thickness, bool fill)
{
    int64_t right = (int64_t)r->x + r->width - 1, bottom = (int64_t)r->y + r->height - 1;
    if (fill) {
        const esp_vision_libs_pixel_format_t format = image->pixfmt == PIXFORMAT_BINARY ? ESP_VISION_LIBS_GRAY1 :
                                                      image->pixfmt == PIXFORMAT_GRAYSCALE ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE;
        const size_t stride = evl_image_row_bytes(image->w, format);
        esp_vision_libs_image_buffer_t packed = {
            image->data, stride * image->h, image->w, image->h, stride, format
        };
        fill_rectangle(&packed, r, color);
    } else {
        clipped_line(image, r->x, r->y, right, r->y, color, thickness);
        clipped_line(image, right, r->y, right, bottom, color, thickness);
        clipped_line(image, right, bottom, r->x, bottom, color, thickness);
        clipped_line(image, r->x, bottom, r->x, r->y, color, thickness);
    }
}
static void circle_values(image_t *image, int64_t x, int64_t y, uint64_t radius, int color, uint32_t thickness, bool fill)
{
    if (!radius) {
        if (x >= 0 && y >= 0 && x < image->w && y < image->h) {
            imlib_set_pixel(image, (int)x, (int)y, color);
        }
        return;
    }
    double outer = radius + thickness / 2;
    unsigned native_limit = IM_MIN(32767, IM_MAX(64, 4 * IM_MAX(image->w, image->h)));
    if (x + outer < 0 || y + outer < 0 || x - outer >= image->w || y - outer >= image->h) {
        return;
    }
    if (radius > native_limit || thickness > native_limit || x < INT32_MIN + outer || x > INT32_MAX - outer || y < INT32_MIN + outer || y > INT32_MAX - outer) {
        scan_ellipse(image, x, y, fill ? outer : radius, fill ? outer : radius, 0, color, thickness, fill);
        return;
    }
    imlib_draw_circle(image, (int)x, (int)y, (int)radius, color, (int)thickness, fill);
}
static void circle(image_t *image, const esp_vision_libs_circle_geometry_t *r, int color, uint32_t thickness, bool fill)
{
    circle_values(image, r->x, r->y, r->radius, color, thickness, fill);
}
static void ellipse(image_t *image, const esp_vision_libs_ellipse_geometry_t *e, int color, uint32_t thickness, bool fill)
{
    double bound = fmax(e->radius_x, e->radius_y) + (fill ? 0 : thickness * 0.5);
    if (e->x + bound < 0 || e->y + bound < 0 || e->x - bound >= image->w || e->y - bound >= image->h) {
        return;
    }
    unsigned native_limit = IM_MIN(32767, IM_MAX(64, 4 * IM_MAX(image->w, image->h)));
    if ((uint32_t)e->radius_x > native_limit || (uint32_t)e->radius_y > native_limit || thickness > native_limit || e->x < INT32_MIN + bound || e->x > INT32_MAX - bound || e->y < INT32_MIN + bound || e->y > INT32_MAX - bound) {
        scan_ellipse(image, e->x, e->y, e->radius_x, e->radius_y, e->rotation_degrees, color, thickness, fill);
        return;
    }
    imlib_draw_ellipse(image, e->x, e->y, e->radius_x, e->radius_y, (int)fmodf(e->rotation_degrees, 180), color, (int)thickness, fill);
}
static void polygon_fill(image_t *image, const esp_vision_libs_point_t *p, size_t n, int color)
{
    for (int y = 0; y < image->h; ++y) {
        for (int x = 0; x < image->w; ++x) {
            bool inside = false;
            for (size_t i = 0, j = n - 1; i < n; j = i++) {
                if ((p[i].y > y) != (p[j].y > y)) {
                    double edge = p[i].x + ((double)p[j].x - p[i].x) * ((double)y - p[i].y) / ((double)p[j].y - p[i].y);
                    if (x < edge) {
                        inside = !inside;
                    }
                }
            }
            if (inside) {
                imlib_set_pixel(image, x, y, color);
            }
        }
    }
}
static bool draw_can_borrow(const esp_vision_libs_image_buffer_t *image)
{
    const esp_vision_libs_image_view_t view = {
        image->data, image->capacity_bytes, image->width, image->height, image->stride_bytes, image->format
    };
    return evl_image_is_packed(&view);
}

esp_vision_libs_status_t evl_image_backend_rectangle_workspace(
    const esp_vision_libs_image_buffer_t *image, size_t *workspace_bytes)
{
    if (image->format > ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (!evl_image_capacity(image)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    if (draw_can_borrow(image)) {
        *workspace_bytes = 0;
        return ESP_VISION_LIBS_OK;
    }
    size_t image_bytes = evl_image_row_bytes(image->width, image->format) * image->height;
    return evl_native_scratch_bound(image_bytes, workspace_bytes) ? ESP_VISION_LIBS_OK : ESP_VISION_LIBS_NO_MEMORY;
}

static size_t shape_mask_bytes(uint32_t width, uint32_t height)
{
    return evl_image_row_bytes(width, ESP_VISION_LIBS_GRAY1) * height;
}

esp_vision_libs_status_t evl_image_backend_mask_workspace(
    const esp_vision_libs_image_buffer_t *image, size_t *workspace_bytes)
{
    size_t staging;
    esp_vision_libs_status_t status = evl_image_backend_rectangle_workspace(image, &staging);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    size_t mask;
    if (!evl_native_scratch_bound(shape_mask_bytes(image->width, image->height), &mask) ||
            mask > SIZE_MAX - staging) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    *workspace_bytes = staging + mask;
    return ESP_VISION_LIBS_OK;
}

static esp_vision_libs_status_t draw_execute(evl_imlib_scope_t *scope, void *arg)
{
    draw_request_t *r = arg;
    if (!evl_image_capacity(r->image)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    if (r->op == DRAW_DRAW_TEXT) {
        const esp_vision_libs_text_config_t *text = r->config;
        const double extent = (double)r->text.size_bytes *
                              (16.0 * text->scale + fabs((double)text->x_spacing) + fabs((double)text->y_spacing));
        if (extent + fabs((double)r->position.x) + fabs((double)r->position.y) > INT32_MAX / 2) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        if (r->text.size_bytes == 0) {
            return ESP_VISION_LIBS_OK;
        }
    }
    /* These operations have no fallible work after their first write. */
    const bool fill = r->op == DRAW_DRAW_RECTANGLE && ((const esp_vision_libs_draw_config_t *)r->config)->fill;
    const bool direct = (r->op == DRAW_DRAW_CLEAR || fill || draw_can_borrow(r->image)) &&
                        !evl_context_overlaps(evl_imlib_context(scope), r->image->data, r->image->capacity_bytes);
    if (r->op == DRAW_DRAW_CLEAR && direct) {
        const esp_vision_libs_image_view_t *mask = ((const esp_vision_libs_mask_config_t *)r->config)->mask;
#if defined(ESP_VISION_LIBS_RISCV_PIE_DRAW_FILL) && defined(CONFIG_IDF_TARGET_ESP32P4)
        if (!mask && r->image->format != ESP_VISION_LIBS_GRAY1) {
            const esp_vision_libs_rect_t all = {0, 0, r->image->width, r->image->height};
            fill_rectangle(r->image, &all, evl_image_color(r->image->format, r->color));
            return ESP_VISION_LIBS_OK;
        }
#endif
        clear_pixels(r->image, mask, evl_image_color(r->image->format, r->color));
        return ESP_VISION_LIBS_OK;
    }
    if (fill && direct) {
        const esp_vision_libs_draw_config_t *style = r->config;
        fill_rectangle(r->image, r->geometry, evl_image_color(r->image->format, style->color));
        return ESP_VISION_LIBS_OK;
    }
    image_t image = direct ? (image_t) {
        .w = r->image->width, .h = r->image->height,
        .pixfmt = evl_image_pixformat(r->image->format), .data = r->image->data
} :
    evl_image_stage_buffer(r->image);
    const esp_vision_libs_draw_config_t *style = r->config;
    const esp_vision_libs_marker_config_t *marker = r->config;
    int c = r->op == DRAW_DRAW_CLEAR ? evl_image_color(r->image->format, r->color) : r->op >= DRAW_IMAGE_MASK_RECTANGLE ? 1 :
            r->op == DRAW_DRAW_TEXT ? evl_image_color(r->image->format, ((const esp_vision_libs_text_config_t *)r->config)->color) : evl_image_color(r->image->format, style->color);
    uint32_t thickness = (r->op == DRAW_DRAW_CLEAR || r->op == DRAW_DRAW_TEXT || r->op >= DRAW_IMAGE_MASK_RECTANGLE) ? 1 : style->thickness;
    image_t mask = {0};
    image_t *target = &image;
    if (r->op >= DRAW_IMAGE_MASK_RECTANGLE) {
        mask = (image_t) {
            .w = image.w, .h = image.h, .pixfmt = PIXFORMAT_BINARY
        };
        mask.data = fb_alloc0(shape_mask_bytes(image.w, image.h), FB_ALLOC_NO_HINT);
        target = &mask;
    }
    switch (r->op) {
    case DRAW_DRAW_CLEAR: {
        const esp_vision_libs_image_view_t *mask = ((const esp_vision_libs_mask_config_t *)r->config)->mask;
        const size_t stride = evl_image_row_bytes(r->image->width, r->image->format);
        esp_vision_libs_image_buffer_t staged = {
            image.data, stride * image.h, image.w, image.h, stride, r->image->format
        };
        clear_pixels(&staged, mask, c);
        break;
    }
    case DRAW_DRAW_LINE: {
        const esp_vision_libs_segment_t *l = r->geometry;
        clipped_line(&image, l->p1.x, l->p1.y, l->p2.x, l->p2.y, c, thickness);
        break;
    }
    case DRAW_DRAW_RECTANGLE:
    case DRAW_IMAGE_MASK_RECTANGLE:
        rectangle(target, r->geometry, c, thickness, r->op == DRAW_IMAGE_MASK_RECTANGLE || style->fill);
        break;
    case DRAW_DRAW_CIRCLE:
    case DRAW_IMAGE_MASK_CIRCLE:
        circle(target, r->geometry, c, thickness, r->op == DRAW_IMAGE_MASK_CIRCLE || style->fill);
        break;
    case DRAW_DRAW_ELLIPSE:
    case DRAW_IMAGE_MASK_ELLIPSE:
        ellipse(target, r->geometry, c, thickness, r->op == DRAW_IMAGE_MASK_ELLIPSE || style->fill);
        break;
    case DRAW_DRAW_TEXT: {
        const esp_vision_libs_text_config_t *t = r->config;
        evl_native_draw_string_bytes(&image, r->position.x, r->position.y, (const char *)r->text.data, r->text.size_bytes, c, t->scale, t->x_spacing, t->y_spacing, t->mono_space,
                                     t->char_rotation, t->char_hmirror, t->char_vflip, t->string_rotation, t->string_hmirror, t->string_vflip);
        break;
    }
    case DRAW_DRAW_CROSS:
        clipped_line(&image, (int64_t)r->position.x - marker->size, r->position.y, (int64_t)r->position.x + marker->size, r->position.y, c, thickness);
        clipped_line(&image, r->position.x, (int64_t)r->position.y - marker->size, r->position.x, (int64_t)r->position.y + marker->size, c, thickness);
        break;
    case DRAW_DRAW_ARROW: {
        const esp_vision_libs_segment_t *l = r->geometry;
        clipped_line(&image, l->p1.x, l->p1.y, l->p2.x, l->p2.y, c, thickness);
        float dx = (float)((double)l->p2.x - l->p1.x), dy = (float)((double)l->p2.y - l->p1.y);
        float length = fast_sqrtf(dx * dx + dy * dy), ux = length ? dx / length : 0, uy = length ? dy / length : 0;
        for (int sign = -1; sign <= 1; sign += 2) {
            double ax = l->p2.x - (marker->size * ux) + sign * (marker->size * -uy * 0.5f);
            double ay = l->p2.y - (marker->size * uy) + sign * (marker->size * ux * 0.5f);
            clipped_line(&image, l->p2.x, l->p2.y, llround(ax), llround(ay), c, thickness);
        }
        break;
    }
    case DRAW_DRAW_POLYLINE: {
        const esp_vision_libs_point_t *p = r->geometry;
        if (style->fill && r->count >= 3) {
            polygon_fill(&image, p, r->count, c);
        }
        for (size_t i = 0; i < r->count; ++i) {
            size_t j = (i + 1) % r->count;
            clipped_line(&image, p[i].x, p[i].y, p[j].x, p[j].y, c, thickness);
            if (marker->size) {
                circle_values(&image, p[i].x, p[i].y, marker->size, c, thickness, style->fill);
            }
        }
        break;
    }
    case DRAW_DRAW_KEYPOINTS: {
        const esp_vision_libs_draw_keypoint_t *p = r->geometry;
        for (size_t i = 0; i < r->count; ++i) {
            /* All angles are validated before entering the rasterizer. */
            float radians = fmodf(p[i].angle_degrees, 360) * IMLIB_PI / 180;
            clipped_line(&image, p[i].x, p[i].y, (int64_t)p[i].x + (int64_t)(cosf(radians)*marker->size), (int64_t)p[i].y + (int64_t)(sinf(radians)*marker->size), c, thickness);
            esp_vision_libs_circle_geometry_t g = {p[i].x, p[i].y, marker->size >= 2 ? (marker->size - 2) / 2 : 0};
            circle(&image, &g, c, thickness, style->fill);
        }
        break;
    }
    }
    if (target == &mask) {
        apply_shape_mask(&image, &mask, r->image->format);
    }
    if (!direct) {
        evl_image_commit(&image, r->image, NULL);
    }
    return ESP_VISION_LIBS_OK;
}
esp_vision_libs_status_t evl_image_backend_draw_run(esp_vision_libs_context_t context, draw_request_t *r, size_t config_bytes)
{
    if (evl_image_readonly_alias(r->image, r->config, config_bytes) || evl_image_readonly_alias(r->image, r->geometry, r->geometry_bytes) ||
            evl_image_readonly_alias(r->image, r->text.data, r->text.size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (r->op == DRAW_DRAW_CLEAR) {
        const esp_vision_libs_image_view_t *m = ((const esp_vision_libs_mask_config_t *)r->config)->mask;
        if (m && (evl_image_readonly_alias(r->image, m, sizeof(*m)) || evl_image_readonly_alias(r->image, m->data, m->size_bytes))) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    if (r->image->format > ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    return evl_native_execute(context, draw_execute, r);
}
