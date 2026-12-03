/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "png_decode.h"
#include "png_stream.h"
#include "evl_resource.h"
#include <png.h>
#include <setjmp.h>
#include <stdalign.h>
#include <string.h>

/* This state is owned by the caller of the setjmp-containing function, so
 * callback updates remain valid when libpng longjmps back to that function. */
typedef struct {
    esp_vision_libs_context_t context;
    esp_vision_libs_image_buffer_t *destination;
    esp_vision_libs_color_t background;
    evl_png_stream_t stream;
    esp_vision_libs_status_t error;
    png_structp png;
    png_infop info;
    uint8_t *row;
} decode_state_t;

static png_voidp allocate(png_structp png, png_alloc_size_t size)
{
    decode_state_t *s = png_get_mem_ptr(png);
    void *data = NULL;
    if (!s || !size || evl_alloc(s->context, EVL_POOL_PSRAM, size, alignof(max_align_t), false, &data) != ESP_VISION_LIBS_OK) {
        if (s) {
            s->error = ESP_VISION_LIBS_NO_MEMORY;
        }
        return NULL;
    }
    return data;
}
static void deallocate(png_structp png, png_voidp data)
{
    decode_state_t *s = png_get_mem_ptr(png);
    if (s && data) {
        evl_free(s->context, data);
    }
}
static void error_fn(png_structp png, png_const_charp message)
{
    (void)message;
    png_longjmp(png, 1);
}
static void warning_fn(png_structp png, png_const_charp message)
{
    /* Invalid structure and extra inflate data must not be accepted as a
     * warning. Ancillary chunks are already removed by our stream. */
    png_error(png, message);
}
static void read_fn(png_structp png, png_bytep output, png_size_t length)
{
    decode_state_t *s = png_get_io_ptr(png);
    esp_vision_libs_status_t status = evl_png_stream_read(&s->stream, output, length);
    if (status != ESP_VISION_LIBS_OK) {
        s->error = status;
        png_error(png, "PNG stream error");
    }
}
static uint32_t sample(const uint8_t *row, uint32_t index, unsigned depth)
{
    if (depth == 16) {
        return (uint32_t)row[index * 2] << 8 | row[index * 2 + 1];
    }
    if (depth == 8) {
        return row[index];
    }
    uint32_t bit = index * depth;
    return (row[bit / 8] >> (8 - depth - bit % 8)) & ((1U << depth) - 1);
}
static uint32_t to16(uint32_t value, unsigned depth)
{
    uint32_t max = (UINT32_C(1) << depth) - 1;
    return (uint32_t)(((uint64_t)value * 65535U + max / 2U) / max);
}
static uint8_t composite(uint32_t channel, uint32_t alpha, uint8_t background)
{
    const uint64_t max = 65535;
    uint64_t t = (uint64_t)channel * alpha + (uint64_t)background * 257U * (max - alpha);
    return (uint8_t)((t * 255U + max * max / 2U) / (max * max));
}

static void store(uint8_t *out, bool gray, uint32_t x, unsigned red, unsigned green, unsigned blue)
{
    if (gray) {
        out[x] = (uint8_t)((38U * red + 75U * green + 15U * blue) >> 7);
    } else {
        uint16_t rgb565 = (uint16_t)(((red & 0xf8U) << 8) | ((green & 0xfcU) << 3) | (blue >> 3));
        out[2 * x] = (uint8_t)rgb565;
        out[2 * x + 1] = (uint8_t)(rgb565 >> 8);
    }
}

/* 8-bit samples would all be multiplied by 257 by the general path. The
 * factors cancel, giving the same nearest result with 32-bit arithmetic. */
static unsigned composite_8(unsigned channel, unsigned alpha, unsigned background)
{
    return (channel * alpha + background * (255U - alpha) + 127U) / 255U;
}

static void decode_row_8(const uint8_t *row, uint8_t *out, uint32_t count, bool gray,
                         int color_type, png_color_16p transparent, esp_vision_libs_color_t background)
{
    if (color_type == PNG_COLOR_TYPE_GRAY && !transparent) {
        if (gray) {
            memcpy(out, row, count);
        } else {
            for (uint32_t x = 0; x < count; ++x) {
                unsigned g = row[x];
                store(out, false, x, g, g, g);
            }
        }
        return;
    }
    if (color_type == PNG_COLOR_TYPE_RGB && !transparent) {
        for (uint32_t x = 0; x < count; ++x, row += 3) {
            store(out, gray, x, row[0], row[1], row[2]);
        }
        return;
    }
    const bool gray_source = color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA;
    const bool has_alpha = color_type == PNG_COLOR_TYPE_GRAY_ALPHA || color_type == PNG_COLOR_TYPE_RGB_ALPHA;
    const unsigned channels = (gray_source ? 1 : 3) + has_alpha;
    for (uint32_t x = 0; x < count; ++x, row += channels) {
        unsigned r = row[0], g = gray_source ? r : row[1], b = gray_source ? r : row[2];
        if (has_alpha) {
            unsigned alpha = row[channels - 1];
            r = composite_8(r, alpha, background.r);
            g = composite_8(g, alpha, background.g);
            b = composite_8(b, alpha, background.b);
        } else if (gray_source ? r == transparent->gray :
                   r == transparent->red && g == transparent->green && b == transparent->blue) {
            r = background.r;
            g = background.g;
            b = background.b;
        }
        store(out, gray, x, r, g, b);
    }
}

static void pixel(decode_state_t *s, const uint8_t *row, uint32_t subx, uint32_t x, uint32_t y,
                  unsigned depth, int color_type, png_colorp palette, int palette_count,
                  png_bytep transparency, int transparency_count, png_color_16p transparent)
{
    uint32_t c[3], alpha = 65535;
    if (color_type == PNG_COLOR_TYPE_PALETTE) {
        uint32_t index = sample(row, subx, depth);
        if (index >= (uint32_t)palette_count) {
            png_error(s->png, "palette index out of range");
        }
        c[0] = (uint32_t)palette[index].red * 257U;
        c[1] = (uint32_t)palette[index].green * 257U;
        c[2] = (uint32_t)palette[index].blue * 257U;
        if (index < (uint32_t)transparency_count) {
            alpha = (uint32_t)transparency[index] * 257U;
        }
    } else {
        unsigned channels = color_type == PNG_COLOR_TYPE_GRAY ? 1 : color_type == PNG_COLOR_TYPE_GRAY_ALPHA ? 2 :
                            color_type == PNG_COLOR_TYPE_RGB ? 3 : 4;
        uint32_t raw[4] = {0};
        for (unsigned i = 0; i < channels; ++i) {
            raw[i] = sample(row, subx * channels + i, depth);
        }
        if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA) {
            c[0] = c[1] = c[2] = to16(raw[0], depth);
            if (color_type == PNG_COLOR_TYPE_GRAY_ALPHA) {
                alpha = to16(raw[1], depth);
            } else if (transparent && raw[0] == transparent->gray) {
                alpha = 0;
            }
        } else {
            for (unsigned i = 0; i < 3; ++i) {
                c[i] = to16(raw[i], depth);
            }
            if (color_type == PNG_COLOR_TYPE_RGB_ALPHA) {
                alpha = to16(raw[3], depth);
            } else if (transparent && raw[0] == transparent->red && raw[1] == transparent->green && raw[2] == transparent->blue) {
                alpha = 0;
            }
        }
    }
    uint8_t red = composite(c[0], alpha, s->background.r);
    uint8_t green = composite(c[1], alpha, s->background.g);
    uint8_t blue = composite(c[2], alpha, s->background.b);
    uint8_t *out = (uint8_t *)s->destination->data + (size_t)y * s->destination->stride_bytes;
    store(out, s->destination->format == ESP_VISION_LIBS_GRAY8, x, red, green, blue);
}
static esp_vision_libs_status_t decode(decode_state_t *s)
{
    s->png = png_create_read_struct_2(PNG_LIBPNG_VER_STRING, s, error_fn, warning_fn, s, allocate, deallocate);
    if (!s->png) {
        return s->error == ESP_VISION_LIBS_NO_MEMORY ? s->error : ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (setjmp(png_jmpbuf(s->png))) {
        return s->error;
    }
    s->info = png_create_info_struct(s->png);
    if (!s->info) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    png_set_read_fn(s->png, s, read_fn);
    png_set_crc_action(s->png, PNG_CRC_ERROR_QUIT, PNG_CRC_ERROR_QUIT);
    png_read_info(s->png, s->info);
    uint32_t width = png_get_image_width(s->png, s->info), height = png_get_image_height(s->png, s->info);
    unsigned depth = png_get_bit_depth(s->png, s->info);
    int color_type = png_get_color_type(s->png, s->info);
    bool interlaced = png_get_interlace_type(s->png, s->info) == PNG_INTERLACE_ADAM7;
    if (width != s->destination->width || height != s->destination->height) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    png_colorp palette = NULL;
    int palette_count = 0;
    png_get_PLTE(s->png, s->info, &palette, &palette_count);
    png_bytep transparency = NULL;
    int transparency_count = 0;
    png_color_16p transparent = NULL;
    png_get_tRNS(s->png, s->info, &transparency, &transparency_count, &transparent);
    if (color_type == PNG_COLOR_TYPE_PALETTE && (!palette || palette_count <= 0)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    size_t row_bytes = png_get_rowbytes(s->png, s->info);
    if (evl_alloc(s->context, EVL_POOL_PSRAM, row_bytes, alignof(max_align_t), false, (void **)&s->row) != ESP_VISION_LIBS_OK) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    const bool direct_8 = depth == 8 && !interlaced && color_type != PNG_COLOR_TYPE_PALETTE;
    for (unsigned pass = 0; pass < (interlaced ? 7U : 1U); ++pass) {
        uint32_t cols = interlaced ? PNG_PASS_COLS(width, pass) : width;
        uint32_t rows = interlaced ? PNG_PASS_ROWS(height, pass) : height;
        if (!cols) {
            continue;
        }
        for (uint32_t suby = 0; suby < rows; ++suby) {
            uint32_t y = interlaced ? PNG_ROW_FROM_PASS_ROW(suby, pass) : suby;
            png_read_row(s->png, s->row, NULL);
            if (direct_8) {
                uint8_t *out = (uint8_t *)s->destination->data + (size_t)y * s->destination->stride_bytes;
                decode_row_8(s->row, out, width, s->destination->format == ESP_VISION_LIBS_GRAY8,
                             color_type, transparent, s->background);
                continue;
            }
            for (uint32_t subx = 0; subx < cols; ++subx) {
                uint32_t x = interlaced ? PNG_COL_FROM_PASS_COL(subx, pass) : subx;
                pixel(s, s->row, subx, x, y, depth, color_type, palette, palette_count,
                      transparency, transparency_count, transparent);
            }
        }
    }
    png_read_end(s->png, NULL);
    return evl_png_stream_finish(&s->stream);
}
esp_vision_libs_status_t evl_png_decode_locked(esp_vision_libs_context_t context,
                                               esp_vision_libs_bytes_view_t encoded, esp_vision_libs_image_buffer_t *destination,
                                               esp_vision_libs_color_t background)
{
    decode_state_t state = {.context = context, .destination = destination, .background = background,
                            .error = ESP_VISION_LIBS_BACKEND_ERROR
                           };
    evl_png_stream_init(&state.stream, encoded);
    esp_vision_libs_status_t status = decode(&state);
    if (state.row) {
        evl_free(context, state.row);
    }
    if (state.png) {
        png_destroy_read_struct(&state.png, state.info ? &state.info : NULL, NULL);
    }
    return status;
}
