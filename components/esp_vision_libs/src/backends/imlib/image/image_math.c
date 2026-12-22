/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"
#include "evl_image_internal.h"
#include "validation_area.h"

typedef struct {
    math_op_t op;
    const esp_vision_libs_image_view_t *source;
    const esp_vision_libs_operand_t *operand;
    const esp_vision_libs_math_config_t *config;
    esp_vision_libs_image_buffer_t *destination;
} math_request_t;
static image_t operand_stage(const esp_vision_libs_image_view_t *v)
{
    if (v->format != ESP_VISION_LIBS_RGB888) {
        return evl_image_stage(v);
    }
    image_t image = {.w = v->width, .h = v->height, .pixfmt = PIXFORMAT_RGB565};
    image.data = fb_alloc(v->width * v->height * 2, 0);
    for (uint32_t y = 0; y < v->height; ++y) {
        for (uint32_t x = 0; x < v->width; ++x) {
            float rgb[3];
            evl_image_read_rgb(v, x, y, rgb);
            ((uint16_t *)image.data)[y * v->width + x] = COLOR_R8_G8_B8_TO_RGB565((int)rgb[0], (int)rgb[1], (int)rgb[2]);
        }
    }
    return image;
}
static image_t draw_channel(const esp_vision_libs_image_view_t *view, int channel)
{
    image_t image = {.w = view->width, .h = view->height, .pixfmt = PIXFORMAT_GRAYSCALE};
    image.data = fb_alloc(view->width * view->height, 0);
    for (uint32_t y = 0; y < view->height; y++)for (uint32_t x = 0; x < view->width; x++) {
            float rgb[3];
            evl_image_read_rgb(view, x, y, rgb);
            image.data[(size_t)y * view->width + x] = rgb[channel];
        }
    return image;
}
typedef struct {
    esp_vision_libs_image_buffer_t stage;
    const esp_vision_libs_image_view_t *mask;
} rgb888_row_state_t;
static void rgb888_row(int start, int end, int y, imlib_draw_row_data_t *data)
{
    rgb888_row_state_t *state = data->callback_arg;
    for (int x = start; x < end; x++) {
        if (state->mask && !evl_image_mask_pixel(state->mask, x, y)) {
            continue;
        }
        unsigned index = 0;
        esp_vision_libs_color_t rgb;
        if (data->src_img_pixfmt == PIXFORMAT_RGB565) {
            uint16_t pixel = ((const uint16_t *)data->row_buffer)[x];
            rgb = (esp_vision_libs_color_t) {
                COLOR_RGB565_TO_R8(pixel), COLOR_RGB565_TO_G8(pixel), COLOR_RGB565_TO_B8(pixel)
            };
            index = data->rgb_channel < 0 ? COLOR_RGB565_TO_Y(pixel) : data->rgb_channel == 0 ? rgb.r : data->rgb_channel == 1 ? rgb.g : rgb.b;
            if (data->rgb_channel >= 0)rgb = (esp_vision_libs_color_t) {
                index, index, index
            };
        } else {
            index = data->src_img_pixfmt == PIXFORMAT_BINARY ? (((const uint32_t *)data->row_buffer)[x / 32] >> (x % 32) & 1) * 255 : ((const uint8_t *)data->row_buffer)[x];
            rgb = (esp_vision_libs_color_t) {
                index, index, index
            };
        }
        if (data->color_palette) {
            uint16_t pixel = data->color_palette[index];
            rgb = (esp_vision_libs_color_t) {
                COLOR_RGB565_TO_R8(pixel), COLOR_RGB565_TO_G8(pixel), COLOR_RGB565_TO_B8(pixel)
            };
        }
        unsigned alpha = fast_roundf(data->alpha * 256 / 255.0f);
        if (data->alpha_palette) {
            alpha = fast_roundf(alpha * data->alpha_palette[index] / 255.0f);
        }
        uint8_t *out = (uint8_t *)state->stage.data + (size_t)y * state->stage.stride_bytes + (size_t)x * 3;
        const uint8_t channels[3] = {rgb.r, rgb.g, rgb.b};
        for (int i = 0; i < 3; i++) {
            out[i] = (channels[i] * alpha + (data->black_background ? 0 : out[i] * (256 - alpha))) >> 8;
        }
    }
}
static esp_vision_libs_status_t draw_rgb888(math_request_t *r)
{
    const esp_vision_libs_transform_config_t *c = &r->config->transform;
    image_hint_t hint = evl_image_hints(c);
    uint8_t *planes[3];
    if ((c->color_palette || c->alpha_palette) &&
            (r->operand->kind == ESP_VISION_LIBS_OPERAND_COLOR || r->operand->image->format == ESP_VISION_LIBS_RGB888)) {
        uint8_t color[3] = {r->operand->color.r, r->operand->color.g, r->operand->color.b};
        esp_vision_libs_image_view_t constant = {color, sizeof(color), 1, 1, sizeof(color), ESP_VISION_LIBS_RGB888};
        const esp_vision_libs_image_view_t *source = r->operand->kind == ESP_VISION_LIBS_OPERAND_COLOR ? &constant : r->operand->image;
        rectangle_t roi = evl_image_roi(source, r->config->source_roi);
        esp_vision_libs_transform_config_t config = *c;
        if (r->operand->kind == ESP_VISION_LIBS_OPERAND_COLOR) {
            config.aspect = ESP_VISION_LIBS_ASPECT_IGNORE;
        }
        evl_image_rgb888_render(source, &roi, &config, r->source, r->destination, r->config->x, r->config->y);
        return ESP_VISION_LIBS_OK;
    }
    bool native_color = c->color_palette || c->alpha_palette || (r->operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE && r->operand->image->format >= ESP_VISION_LIBS_BAYER_BGGR8);
    if (native_color) {
        size_t bytes = (size_t)r->source->width * r->source->height * 3;
        rgb888_row_state_t state = {.stage = {fb_alloc(bytes, 0), bytes, r->source->width, r->source->height, (size_t)r->source->width * 3, ESP_VISION_LIBS_RGB888}, .mask = c->mask};
        for (uint32_t y = 0; y < r->source->height; y++) {
            memcpy((uint8_t *)state.stage.data + y * state.stage.stride_bytes, (const uint8_t *)r->source->data + y * r->source->stride_bytes, state.stage.stride_bytes);
        }
        image_t destination = {.w = r->source->width, .h = r->source->height, .pixfmt = PIXFORMAT_RGB565, .data = fb_alloc0(r->source->width * r->source->height * 2, 0)}, source;
        uint32_t pixel = 0;
        if (r->operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE) {
            source = operand_stage(r->operand->image);
        } else {
            pixel = COLOR_R8_G8_B8_TO_RGB565(r->operand->color.r, r->operand->color.g, r->operand->color.b);
            source = (image_t) {
                .w = 1, .h = 1, .pixfmt = PIXFORMAT_RGB565, .data = (void *)&pixel
            };
            hint |= IMAGE_HINT_SCALE_ASPECT_IGNORE;
        }
        rectangle_t roi = r->config->source_roi ? (rectangle_t) {
            r->config->source_roi->x, r->config->source_roi->y, r->config->source_roi->width, r->config->source_roi->height
}:
        (rectangle_t) {
            0, 0, source.w, source.h
        };
        imlib_draw_image(&destination, &source, r->config->x, r->config->y, c->x_scale, c->y_scale, &roi, c->rgb_channel, c->alpha, c->color_palette, c->alpha_palette, hint, NULL, rgb888_row, &state, NULL);
        for (uint32_t y = 0; y < r->destination->height; y++) {
            memcpy((uint8_t *)r->destination->data + y * r->destination->stride_bytes, (const uint8_t *)state.stage.data + y * state.stage.stride_bytes, state.stage.stride_bytes);
        }
        return ESP_VISION_LIBS_OK;
    }
    image_t mask, *mp = NULL;
    if (c->mask) {
        mask = evl_image_stage(c->mask);
        mp = &mask;
    }
    for (int channel = 0; channel < 3; channel++) {
        image_t destination = draw_channel(r->source, channel), source;
        uint8_t color = 0;
        if (r->operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE) {
            source = draw_channel(r->operand->image, c->rgb_channel >= 0 ? c->rgb_channel : channel);
        } else {
            const esp_vision_libs_color_t rgb = r->operand->color;
            color = channel == 0 ? rgb.r : channel == 1 ? rgb.g : rgb.b;
            source = (image_t) {
                .w = 1, .h = 1, .pixfmt = PIXFORMAT_GRAYSCALE, .data = &color
            };
        }
        if (r->operand->kind == ESP_VISION_LIBS_OPERAND_COLOR) {
            hint |= IMAGE_HINT_SCALE_ASPECT_IGNORE;
        }
        rectangle_t roi = r->config->source_roi ? (rectangle_t) {
            r->config->source_roi->x, r->config->source_roi->y, r->config->source_roi->width, r->config->source_roi->height
}:
        (rectangle_t) {
            0, 0, source.w, source.h
        };
        void *row = mp ? fb_alloc0(destination.w, FB_ALLOC_CACHE_ALIGN) : NULL;
        imlib_draw_image(&destination, &source, r->config->x, r->config->y, c->x_scale, c->y_scale, &roi, -1, c->alpha, c->color_palette, c->alpha_palette, hint, NULL, mp ? imlib_mask_line_op : NULL, mp, row);
        planes[channel] = destination.data;
    }
    for (uint32_t y = 0; y < r->destination->height; y++)for (uint32_t x = 0; x < r->destination->width; x++) {
            size_t i = (size_t)y * r->destination->width + x;
            evl_image_write_native(r->destination, x, y, ((uint32_t)planes[0][i] << 16) | ((uint32_t)planes[1][i] << 8) | planes[2][i]);
        }
    return ESP_VISION_LIBS_OK;
}
static esp_vision_libs_status_t raw_draw(math_request_t *r, bool execute)
{
    const esp_vision_libs_transform_config_t *c = &r->config->transform;
    if (r->operand->kind != ESP_VISION_LIBS_OPERAND_IMAGE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const esp_vision_libs_image_view_t *v = r->operand->image;
    bool bayer = v->format >= ESP_VISION_LIBS_BAYER_BGGR8 && v->format <= ESP_VISION_LIBS_BAYER_RGGB8, yuv = v->format >= ESP_VISION_LIBS_YUYV422;
    if ((!bayer && !yuv) || c->rgb_channel != -1 || c->color_palette || c->alpha_palette || c->alpha != 255 || c->mask || (yuv && c->transpose)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    esp_vision_libs_rect_t roi = r->config->source_roi ? *r->config->source_roi : (esp_vision_libs_rect_t) {
        0, 0, v->width, v->height
    };
    float xs = c->x_scale, ys = c->y_scale;
    if (c->aspect != ESP_VISION_LIBS_ASPECT_EXPLICIT) {
        xs = (float)r->destination->width / roi.width;
        ys = (float)r->destination->height / roi.height;
        if (c->transpose) {
            xs = (float)r->destination->height / roi.width;
            ys = (float)r->destination->width / roi.height;
        }
        if (c->aspect == ESP_VISION_LIBS_ASPECT_KEEP) {
            xs = ys = IM_MIN(xs, ys);
        } else if (c->aspect == ESP_VISION_LIBS_ASPECT_EXPAND) {
            xs = ys = IM_MAX(xs, ys);
        }
    }
    if (xs != 1 || ys != 1) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    int64_t x0 = r->config->x, y0 = r->config->y;
    int width = c->transpose ? roi.height : roi.width, height = c->transpose ? roi.width : roi.height;
    if (c->center) {
        x0 += (int64_t)floor((r->destination->width - (double)width) / 2);
        y0 += (int64_t)floor((r->destination->height - (double)height) / 2);
    }
    unsigned sx = roi.x + (c->mirror_x ? roi.width - 1 : 0), sy = roi.y + (c->mirror_y ? roi.height - 1 : 0);
    esp_vision_libs_pixel_format_t expected;
    if (bayer) {
        unsigned phase = (v->format - ESP_VISION_LIBS_BAYER_BGGR8) ^ (sx & 1) ^ ((sy & 1) << 1);
        if (c->transpose) {
            phase = ((phase & 1) << 1) | (phase >> 1);
        }
        phase ^= (x0 & 1) | ((y0 & 1) << 1);
        expected = ESP_VISION_LIBS_BAYER_BGGR8 + phase;
    } else {
        expected = ESP_VISION_LIBS_YUYV422 + ((v->format - ESP_VISION_LIBS_YUYV422) ^ (sx & 1) ^ (x0 & 1));
    }
    if (r->destination->format != expected) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (execute) {
        for (int y = 0; y < height; y++)for (int x = 0; x < width; x++) {
                int64_t dx = x0 + x, dy = y0 + y;
                if (dx < 0 || dy < 0 || dx >= r->destination->width || dy >= r->destination->height) {
                    continue;
                }
                unsigned xx = c->transpose ? y : x, yy = c->transpose ? x : y;
                if (c->mirror_x) {
                    xx = roi.width - 1 - xx;
                }
                if (c->mirror_y) {
                    yy = roi.height - 1 - yy;
                }
                evl_image_write_native(r->destination, dx, dy, evl_image_read_native(v, roi.x + xx, roi.y + yy));
            }
    }
    return ESP_VISION_LIBS_OK;
}
static bool draw_direct_rgb565(const math_request_t *r)
{
#if OMV_GPU_ENABLE == 0
    const esp_vision_libs_transform_config_t *c = &r->config->transform;
    if (r->op != MATH_DRAW || r->operand->kind != ESP_VISION_LIBS_OPERAND_IMAGE ||
            c->mask || c->transpose || c->color_palette || c->alpha_palette ||
            c->rgb_channel != -1 || c->extract_channel_first || c->apply_palette_first) {
        return false;
    }
    const esp_vision_libs_image_view_t *source = r->operand->image;
    const esp_vision_libs_image_buffer_t *destination = r->destination;
    return source->format == ESP_VISION_LIBS_RGB565_LE && destination->format == ESP_VISION_LIBS_RGB565_LE &&
           source->stride_bytes == (size_t)source->width * 2 && destination->stride_bytes == (size_t)destination->width * 2 &&
           !(source->width & 1) && !(destination->width & 1) &&
           !(((uintptr_t)source->data | (uintptr_t)destination->data) & 3);
#else
    (void)r;
    return false;
#endif
}
static bool draw_band_eligible(const math_request_t *r)
{
#if OMV_GPU_ENABLE == 0
    const esp_vision_libs_transform_config_t *c = &r->config->transform;
    if (r->op != MATH_DRAW || r->operand->kind != ESP_VISION_LIBS_OPERAND_IMAGE ||
            c->aspect != ESP_VISION_LIBS_ASPECT_EXPLICIT || c->center ||
            c->transpose || c->mirror_y || c->mask || c->x_scale <= 0 || c->y_scale <= 0 ||
            c->rgb_channel != -1 || c->apply_palette_first ||
            (c->interpolation != ESP_VISION_LIBS_NEAREST && c->interpolation != ESP_VISION_LIBS_BILINEAR)) {
        return false;
    }
    const esp_vision_libs_pixel_format_t source_format = r->operand->image->format;
    const esp_vision_libs_pixel_format_t destination_format = r->destination->format;
    return (source_format == ESP_VISION_LIBS_GRAY8 && destination_format == ESP_VISION_LIBS_RGB565_LE &&
            (c->color_palette || c->alpha_palette)) ||
           (source_format == ESP_VISION_LIBS_RGB565_LE && destination_format == ESP_VISION_LIBS_GRAY8 &&
            !c->color_palette && !c->alpha_palette);
#else
    (void)r;
    return false;
#endif
}

typedef struct {
    esp_vision_libs_image_buffer_t destination;
    esp_vision_libs_image_view_t source;
    rectangle_t roi;
    image_hint_t hint;
    int y;
} draw_band_t;

static bool draw_bands(const math_request_t *r, draw_band_t *band)
{
    band->source = *r->operand->image;
    band->destination = *r->destination;
    image_t shape = {.w = band->destination.width, .h = band->destination.height};
    image_t source_shape = {.w = band->source.width, .h = band->source.height};
    const esp_vision_libs_transform_config_t *c = &r->config->transform;
    band->roi = evl_image_roi(&band->source, r->config->source_roi);
    band->hint = evl_image_hints(c);
    point_t start, end;
    imlib_draw_image_get_bounds(&shape, &source_shape, r->config->x, r->config->y, c->x_scale,
                                c->y_scale, &band->roi, c->alpha, c->alpha_palette, band->hint, &start, &end);
    if (start.x < 0) {
        return false;
    }
    const size_t dst_offset = (size_t)start.y * band->destination.stride_bytes;
    band->destination.data = (uint8_t *)band->destination.data + dst_offset;
    band->destination.capacity_bytes -= dst_offset;
    band->destination.height = end.y - start.y;
    band->y = r->config->y - start.y;

    // Keep the source row width and bilinear neighbors. Translate the ROI with the
    // view so imlib still computes its integer sampling phase from the same pixels.
    const int source_start = IM_MAX(band->roi.y - 1, 0);
    const int source_end = IM_MIN((int)band->source.height, band->roi.y + band->roi.h + 1);
    const size_t src_offset = (size_t)source_start * band->source.stride_bytes;
    band->source.data = (const uint8_t *)band->source.data + src_offset;
    band->source.size_bytes = (source_end - source_start - 1) * band->source.stride_bytes +
                              evl_image_row_bytes(band->source.width, band->source.format);
    band->source.height = source_end - source_start;
    band->roi.y -= source_start;
    return true;
}

static void draw_staged_band(evl_imlib_scope_t *scope, const math_request_t *r)
{
    draw_band_t band;
    if (!draw_bands(r, &band)) {
        return;
    }
    const esp_vision_libs_transform_config_t *c = &r->config->transform;
    image_t destination = evl_image_stage_buffer(&band.destination);
    image_t source = evl_image_borrow_or_stage(evl_imlib_context(scope), &band.source);
    imlib_draw_image(&destination, &source, r->config->x, band.y, c->x_scale, c->y_scale, &band.roi,
                     c->rgb_channel, c->alpha, c->color_palette, c->alpha_palette, band.hint,
                     NULL, NULL, NULL, NULL);
    evl_image_commit(&destination, &band.destination, NULL);
}

static bool draw_scratch_add(size_t *total, size_t payload)
{
    size_t bound;
    if (!evl_native_scratch_bound(payload, &bound) || bound > SIZE_MAX - *total) {
        return false;
    }
    *total += bound;
    return true;
}

static esp_vision_libs_status_t math_execute(evl_imlib_scope_t *scope, void *arg)
{
    math_request_t *r = arg;
    const esp_vision_libs_transform_config_t *c = &r->config->transform;
    if (!evl_image_capacity(r->destination)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    if (r->source->format > ESP_VISION_LIBS_RGB888) {
        return raw_draw(r, true);
    }
    if (r->source->format == ESP_VISION_LIBS_RGB888) {
        return draw_rgb888(r);
    }
    if (r->op == MATH_DRAW && evl_image_draw_indexed(r->operand, r->config, r->destination, true)) {
        return ESP_VISION_LIBS_OK;
    }
    if (draw_band_eligible(r)) {
        draw_staged_band(scope, r);
        return ESP_VISION_LIBS_OK;
    }
    /* evl_image_backend_math_run has already rejected input/output aliasing. For the restricted
     * native RGB565 path, imlib allocates its row scratch before the first
     * destination write and does not allocate again while drawing. Its poll
     * only yields, so an allocation failure still leaves the destination
     * unchanged. Keep transpose, callbacks and format-conversion paths staged:
     * they can allocate after rendering has begun. */
    bool direct = draw_direct_rgb565(r);
    image_t image = direct ? (image_t) {
        .w = r->destination->width, .h = r->destination->height,
        .pixfmt = PIXFORMAT_RGB565, .data = r->destination->data
} : evl_image_stage(r->source), other;
    uint32_t color = 0;
    image_hint_t hint = evl_image_hints(c);
    if (r->operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE) {
        const esp_vision_libs_image_view_t *source = r->operand->image;
        other = direct ? (image_t) {
            .w = source->width, .h = source->height,
            .pixfmt = PIXFORMAT_RGB565, .data = (uint8_t *)source->data
} : operand_stage(source);
    } else {
        color = evl_image_color(r->source->format, r->operand->color);
        other = (image_t) {
            .w = 1, .h = 1, .pixfmt = image.pixfmt, .data = (uint8_t *)&color
        };
        hint |= IMAGE_HINT_SCALE_ASPECT_IGNORE;
    }
    rectangle_t roi = r->config->source_roi ? (rectangle_t) {
        r->config->source_roi->x, r->config->source_roi->y, r->config->source_roi->width, r->config->source_roi->height
}:
    (rectangle_t) {
        0, 0, other.w, other.h
    };
    image_t mask;
    image_t *mp = NULL;
    if (c->mask) {
        mask = evl_image_stage(c->mask);
        mp = &mask;
    }
    const imlib_draw_row_callback_t callbacks[] = {imlib_b_and_line_op, imlib_b_nand_line_op, imlib_b_or_line_op, imlib_b_nor_line_op, imlib_b_xor_line_op, imlib_b_xnor_line_op,
                                                   imlib_add_line_op, imlib_sub_line_op, imlib_rsub_line_op, imlib_min_line_op, imlib_max_line_op, imlib_difference_line_op
                                                  };
    imlib_draw_row_callback_t callback = r->op == MATH_DRAW ? (mp ? imlib_mask_line_op : NULL) : callbacks[r->op];
    void *row = callback ? fb_alloc0(evl_image_row_bytes(image.w, r->source->format), FB_ALLOC_CACHE_ALIGN) : NULL;
    if (r->op != MATH_DRAW) {
        hint |= IMAGE_HINT_BLACK_BACKGROUND;
    }
    imlib_draw_image(&image, &other, r->config->x, r->config->y, c->x_scale, c->y_scale, &roi, c->rgb_channel, c->alpha, c->color_palette, c->alpha_palette, hint, NULL, callback, mp, row);
    if (!direct) {
        evl_image_commit(&image, r->destination, NULL);
    }
    return ESP_VISION_LIBS_OK;
}
/* Validate the actual binary32 geometry before acquiring a context or backend
 * guard, including the aspect mode and the selected source ROI. */
typedef struct {
    uint32_t width, height;
    float sx, sy;
} math_geometry_t;
static bool math_geometry_valid(const esp_vision_libs_image_view_t *source,
                                const esp_vision_libs_operand_t *operand,
                                const esp_vision_libs_math_config_t *config,
                                const esp_vision_libs_image_buffer_t *destination,
                                math_geometry_t *geometry)
{
    const esp_vision_libs_transform_config_t *c = &config->transform;
    uint32_t width = operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE ? operand->image->width : 1;
    uint32_t height = operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE ? operand->image->height : 1;
    if (config->source_roi) {
        width = (uint32_t)config->source_roi->width;
        height = (uint32_t)config->source_roi->height;
    }
    float sx = c->x_scale, sy = c->y_scale;
    bool raw = source->format > ESP_VISION_LIBS_RGB888;
    if (c->aspect != ESP_VISION_LIBS_ASPECT_EXPLICIT || operand->kind == ESP_VISION_LIBS_OPERAND_COLOR) {
        float xs = (float)(c->transpose ? destination->height : destination->width) / (float)width;
        float ys = (float)(c->transpose ? destination->width : destination->height) / (float)height;
        if (operand->kind != ESP_VISION_LIBS_OPERAND_COLOR && c->aspect == ESP_VISION_LIBS_ASPECT_KEEP) {
            xs = ys = IM_MIN(xs, ys);
        } else if (operand->kind != ESP_VISION_LIBS_OPERAND_COLOR && c->aspect == ESP_VISION_LIBS_ASPECT_EXPAND) {
            xs = ys = IM_MAX(xs, ys);
        }
        if (raw) {
            sx = xs;
            sy = ys;
        } else {
            sx *= xs;
            sy *= ys;
        }
    }
    float scaled_width = (float)width * sx;
    float scaled_height = (float)height * sy;
    if (!isfinite(sx) || !isfinite(sy) || !isfinite(scaled_width) || !isfinite(scaled_height) ||
            scaled_width >= 2147483648.0f || scaled_height >= 2147483648.0f) {
        return false;
    }
    uint64_t w = (uint64_t)scaled_width, h = (uint64_t)scaled_height;
    uint64_t x = config->x < 0 ? (uint64_t)(-(int64_t)config->x) : (uint64_t)config->x;
    uint64_t y = config->y < 0 ? (uint64_t)(-(int64_t)config->y) : (uint64_t)config->y;
    if ((c->transpose ? h : w) + x > INT32_MAX / 2 ||
            (c->transpose ? w : h) + y > INT32_MAX / 2) {
        return false;
    }
    *geometry = (math_geometry_t) {
        width, height, sx, sy
    };
    return true;
}

esp_vision_libs_status_t evl_image_backend_draw_image_workspace(
    const esp_vision_libs_image_view_t *source, const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config, esp_vision_libs_image_buffer_t *destination,
    size_t *workspace_bytes)
{
    math_request_t request = {MATH_DRAW, source, operand, config, destination};
    math_geometry_t geometry;
    const esp_vision_libs_transform_config_t *c = &config->transform;
    if (!math_geometry_valid(source, operand, config, destination, &geometry) ||
            !evl_area_safe(c, geometry.width, geometry.height, geometry.sx, geometry.sy,
                           destination->width, destination->height, config->x, config->y, false)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_image_draw_indexed(operand, config, destination, false)) {
        *workspace_bytes = 0;
        return ESP_VISION_LIBS_OK;
    }
    if (!draw_band_eligible(&request)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    draw_band_t band;
    size_t total = 0;
    if (draw_bands(&request, &band)) {
        const size_t dest_row = evl_image_row_bytes(band.destination.width, band.destination.format);
        const size_t source_row = evl_image_row_bytes(band.source.width, band.source.format);
        const size_t render_row = evl_image_row_bytes(band.destination.width, band.source.format);
        // Include the source staging fallback even for packed pixels.
        if (band.destination.height > SIZE_MAX / dest_row || band.source.height > SIZE_MAX / source_row ||
                !draw_scratch_add(&total, band.destination.height * dest_row) ||
                !draw_scratch_add(&total, band.source.height * source_row) ||
                !draw_scratch_add(&total, render_row) ||
                (c->alpha_palette && !draw_scratch_add(&total, 256 * sizeof(uint32_t)))) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    *workspace_bytes = total;
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t evl_image_backend_math_run(esp_vision_libs_context_t context, math_op_t op,
                                                    const esp_vision_libs_image_view_t *source, const esp_vision_libs_operand_t *operand,
                                                    const esp_vision_libs_math_config_t *config, esp_vision_libs_image_buffer_t *destination)
{
    const esp_vision_libs_transform_config_t *c = &config->transform;
    esp_vision_libs_status_t status;
    math_geometry_t geometry;
    if (!math_geometry_valid(source, operand, config, destination, &geometry)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (op != MATH_DRAW && source->format > ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    math_request_t request = {op, source, operand, config, destination};
    if (source->format > ESP_VISION_LIBS_RGB888) {
        status = raw_draw(&request, false);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
    }
    if (!evl_area_safe(c, geometry.width, geometry.height, geometry.sx, geometry.sy,
                       destination->width, destination->height, config->x, config->y, false)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (op == MATH_DRAW) {
        status = evl_image_draw_composite(context, operand, config, destination, geometry.width, geometry.height);
        if (status != ESP_VISION_LIBS_UNSUPPORTED || !context) {
            return status;
        }
    }
    return evl_native_execute(context, math_execute, &request);
}
