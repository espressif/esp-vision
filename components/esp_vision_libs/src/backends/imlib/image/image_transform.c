/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"
#include "evl_image_internal.h"
#include "evl_port.h"
#include "validation_area.h"

image_hint_t evl_image_hints(const esp_vision_libs_transform_config_t *c)
{
    image_hint_t hint = 0;
    const image_hint_t interpolation[] = {0, IMAGE_HINT_AREA, IMAGE_HINT_BILINEAR, IMAGE_HINT_BICUBIC};
    hint |= interpolation[c->interpolation];
    if (c->mirror_x) {
        hint |= IMAGE_HINT_HMIRROR;
    }
    if (c->mirror_y) {
        hint |= IMAGE_HINT_VFLIP;
    }
    if (c->transpose) {
        hint |= IMAGE_HINT_TRANSPOSE;
    }
    if (c->center) {
        hint |= IMAGE_HINT_CENTER;
    }
    if (c->black_background) {
        hint |= IMAGE_HINT_BLACK_BACKGROUND;
    }
    if (c->extract_channel_first) {
        hint |= IMAGE_HINT_EXTRACT_RGB_CHANNEL_FIRST;
    }
    if (c->apply_palette_first) {
        hint |= IMAGE_HINT_APPLY_COLOR_PALETTE_FIRST;
    }
    if (c->aspect == ESP_VISION_LIBS_ASPECT_KEEP) {
        hint |= IMAGE_HINT_SCALE_ASPECT_KEEP;
    }
    if (c->aspect == ESP_VISION_LIBS_ASPECT_EXPAND) {
        hint |= IMAGE_HINT_SCALE_ASPECT_EXPAND;
    }
    if (c->aspect == ESP_VISION_LIBS_ASPECT_IGNORE) {
        hint |= IMAGE_HINT_SCALE_ASPECT_IGNORE;
    }
    return hint;
}
static image_t stage_rgb_channel(const esp_vision_libs_image_view_t *v, int channel)
{
    image_t image = {.w = v->width, .h = v->height, .pixfmt = PIXFORMAT_GRAYSCALE};
    image.data = fb_alloc(v->width * v->height, 0);
    for (uint32_t y = 0; y < v->height; ++y) {
        for (uint32_t x = 0; x < v->width; ++x) {
            float rgb[3];
            evl_image_read_rgb(v, x, y, rgb);
            image.data[y * v->width + x] = rgb[channel];
        }
    }
    return image;
}
static image_t stage_rgb565(evl_imlib_scope_t *scope, const esp_vision_libs_image_view_t *v, bool in_place)
{
    if (v->format != ESP_VISION_LIBS_RGB888) {
        return in_place ? evl_image_stage(v) : evl_image_borrow_or_stage(evl_imlib_context(scope), v);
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
/* RGB888 keeps eight-bit channels through the canonical scalar resampler.
 * Palette lookup and alpha belong to the pixel, not independently to channels. */
void evl_image_rgb888_render(const esp_vision_libs_image_view_t *source_view,
                             const rectangle_t *source_roi,
                             const esp_vision_libs_transform_config_t *config,
                             const esp_vision_libs_image_view_t *background,
                             esp_vision_libs_image_buffer_t *output, int x_offset, int y_offset)
{
    size_t source_bytes = (size_t)source_view->width * source_view->height;
    size_t output_bytes = (size_t)output->width * output->height;
    uint8_t *planes[4];
    bool preprocess = (config->extract_channel_first && config->rgb_channel >= 0) ||
                      (config->apply_palette_first && config->color_palette);
    image_hint_t hint = evl_image_hints(config);
    hint &= ~(IMAGE_HINT_EXTRACT_RGB_CHANNEL_FIRST | IMAGE_HINT_APPLY_COLOR_PALETTE_FIRST);
    for (int channel = 0; channel < 4; channel++) {
        image_t source = {.w = source_view->width, .h = source_view->height, .pixfmt = PIXFORMAT_GRAYSCALE, .data = fb_alloc(source_bytes, 0)};
        for (uint32_t y = 0; y < source_view->height; y++) {
            evl_native_poll();
            const uint8_t *row = (const uint8_t *)source_view->data + (size_t)y * source_view->stride_bytes;
            for (uint32_t x = 0; x < source_view->width; x++) {
                const uint8_t *pixel = row + (size_t)x * 3;
                unsigned value = channel == 3 ? 255 : pixel[channel];
                if (preprocess && channel < 3) {
                    unsigned index = config->rgb_channel >= 0 ? pixel[config->rgb_channel] : COLOR_RGB888_TO_Y(pixel[0], pixel[1], pixel[2]);
                    if (config->color_palette) {
                        uint16_t color = config->color_palette[index];
                        value = channel == 0 ? COLOR_RGB565_TO_R8(color) : channel == 1 ? COLOR_RGB565_TO_G8(color) : COLOR_RGB565_TO_B8(color);
                    } else {
                        value = index;
                    }
                }
                source.data[(size_t)y * source_view->width + x] = value;
            }
        }
        image_t destination = {.w = output->width, .h = output->height, .pixfmt = PIXFORMAT_GRAYSCALE, .data = fb_alloc0(output_bytes, 0)};
        rectangle_t roi = *source_roi;
        imlib_draw_image(&destination, &source, x_offset, y_offset, config->x_scale, config->y_scale, &roi, -1, 255, NULL, NULL, hint, NULL, NULL, NULL, NULL);
        planes[channel] = destination.data;
    }
    /* Stage every result before modifying the caller's destination, including
     * when the background aliases that destination. */
    uint8_t *stage = fb_alloc(output_bytes * 3, 0);
    for (uint32_t y = 0; y < output->height; y++) {
        evl_native_poll();
        for (uint32_t x = 0; x < output->width; x++) {
            size_t i = (size_t)y * output->width + x;
            uint8_t *out = stage + i * 3;
            for (int channel = 0; channel < 3; channel++) {
                out[channel] = background ? ((const uint8_t *)background->data)[(size_t)y * background->stride_bytes + (size_t)x * 3 + channel] : 0;
            }
            if (!planes[3][i] || (background && config->mask && !evl_image_mask_pixel(config->mask, x, y))) {
                continue;
            }
            uint8_t rgb[3] = {planes[0][i], planes[1][i], planes[2][i]};
            int selected = preprocess ? -1 : config->rgb_channel;
            unsigned index = selected >= 0 ? rgb[selected] : COLOR_RGB888_TO_Y(rgb[0], rgb[1], rgb[2]);
            if (selected >= 0) {
                rgb[0] = rgb[1] = rgb[2] = index;
            }
            if (!preprocess && config->color_palette) {
                uint16_t color = config->color_palette[index];
                rgb[0] = COLOR_RGB565_TO_R8(color);
                rgb[1] = COLOR_RGB565_TO_G8(color);
                rgb[2] = COLOR_RGB565_TO_B8(color);
            }
            unsigned alpha = fast_roundf(config->alpha * 256 / 255.0f);
            if (config->alpha_palette) {
                alpha = fast_roundf(alpha * config->alpha_palette[index] / 255.0f);
            }
            for (int channel = 0; channel < 3; channel++) {
                out[channel] = (rgb[channel] * alpha + (config->black_background ? 0 : out[channel] * (256 - alpha))) >> 8;
            }
        }
    }
    for (uint32_t y = 0; y < output->height; y++) {
        memcpy((uint8_t *)output->data + (size_t)y * output->stride_bytes, stage + (size_t)y * output->width * 3, (size_t)output->width * 3);
    }
}
typedef struct {
    const esp_vision_libs_image_view_t *source;
    const esp_vision_libs_rect_t *roi;
    esp_vision_libs_transform_config_t transform;
    esp_vision_libs_image_buffer_t *destination;
    bool exact_resize, direct, in_place;
} transform_request_t;
static bool transform_mask(const transform_request_t *r, uint32_t x, uint32_t y)
{
    const esp_vision_libs_image_view_t *mask = r->transform.mask;
    if (!mask) {
        return true;
    }
    rectangle_t roi = evl_image_roi(r->source, r->roi);
    uint32_t xx = r->transform.transpose ? y : x, yy = r->transform.transpose ? x : y;
    uint32_t w = r->transform.transpose ? r->destination->height : r->destination->width;
    uint32_t h = r->transform.transpose ? r->destination->width : r->destination->height;
    if (r->transform.mirror_x) {
        xx = w - 1 - xx;
    }
    if (r->transform.mirror_y) {
        yy = h - 1 - yy;
    }
    uint64_t step_x = (uint64_t)(65536.0f / r->transform.x_scale);
    uint64_t step_y = (uint64_t)(65536.0f / r->transform.y_scale);
    uint64_t local_x = ((uint64_t)xx * step_x) >> 16;
    uint64_t local_y = ((uint64_t)yy * step_y) >> 16;
    xx = roi.x + (uint32_t)IM_MIN(local_x, (uint32_t)roi.w - 1);
    yy = roi.y + (uint32_t)IM_MIN(local_y, (uint32_t)roi.h - 1);
    return evl_image_mask_pixel(mask, xx, yy);
}
static esp_vision_libs_status_t transform_execute(evl_imlib_scope_t *scope, void *arg)
{
    transform_request_t *r = arg;
    esp_vision_libs_image_buffer_t *d = r->destination;
    if (!evl_image_capacity(d)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    rectangle_t roi = evl_image_roi(r->source, r->roi);
    const esp_vision_libs_transform_config_t *c = &r->transform;
    if (r->direct) {
        image_t source = {
            .w = r->source->width, .h = r->source->height,
            .pixfmt = evl_image_pixformat(r->source->format), .data = (void *)r->source->data,
        };
        image_t destination = {
            .w = d->width, .h = d->height, .pixfmt = source.pixfmt, .data = d->data,
        };
        image_hint_t hint = evl_image_hints(c);
        if (r->exact_resize) {
            hint |= IMAGE_HINT_NATIVE_EXACT_RESIZE;
        }
        imlib_draw_image(&destination, &source, 0, 0, c->x_scale, c->y_scale, &roi, -1, 255,
                         NULL, NULL, hint, NULL, NULL, NULL, NULL);
        return ESP_VISION_LIBS_OK;
    }
    if (d->format > ESP_VISION_LIBS_RGB888) {
        const esp_vision_libs_image_view_t *source = r->source;
        esp_vision_libs_image_view_t staged;
        if (r->in_place) {
            image_t image = evl_image_stage(source);
            size_t stride = evl_image_row_bytes(source->width, source->format);
            staged = (esp_vision_libs_image_view_t) {
                image.data, stride * source->height, source->width, source->height, stride, source->format
            };
            source = &staged;
        }
        for (uint32_t y = 0; y < d->height; y++)for (uint32_t x = 0; x < d->width; x++) {
                uint32_t xx = c->transpose ? y : x, yy = c->transpose ? x : y;
                if (c->mirror_x) {
                    xx = roi.w - 1 - xx;
                }
                if (c->mirror_y) {
                    yy = roi.h - 1 - yy;
                }
                evl_image_write_native(d, x, y, evl_image_read_native(source, roi.x + xx, roi.y + yy));
            }
        return ESP_VISION_LIBS_OK;
    }
    if (d->format == ESP_VISION_LIBS_RGB888 && r->source->format == ESP_VISION_LIBS_RGB888 && (c->color_palette || c->alpha_palette)) {
        evl_image_rgb888_render(r->source, &roi, c, NULL, d, 0, 0);
        if (c->mask) {
            for (uint32_t y = 0; y < d->height; y++) {
                for (uint32_t x = 0; x < d->width; x++) {
                    if (!transform_mask(r, x, y)) {
                        evl_image_write_native(d, x, y, 0);
                    }
                }
            }
        }
        return ESP_VISION_LIBS_OK;
    }
    image_hint_t hint = evl_image_hints(c);
    if (r->exact_resize) {
        hint |= IMAGE_HINT_NATIVE_EXACT_RESIZE;
    }
    /* RGB888's channels retain all eight bits. The canonical grayscale
     * resampler is applied independently, without RGB565 round-tripping. */
    bool planar = d->format == ESP_VISION_LIBS_RGB888 && !c->color_palette &&
                  (r->source->format == ESP_VISION_LIBS_RGB888 || r->source->format == ESP_VISION_LIBS_GRAY8 || r->source->format == ESP_VISION_LIBS_GRAY1);
    if (planar) {
        size_t bytes = (size_t)d->width * d->height;
        uint8_t *planes[3];
        for (int channel = 0; channel < 3; ++channel) {
            image_t source = stage_rgb_channel(r->source, c->rgb_channel >= 0 ? c->rgb_channel : channel);
            image_t destination = {.w = d->width, .h = d->height, .pixfmt = PIXFORMAT_GRAYSCALE};
            destination.data = fb_alloc0(bytes, 0);
            planes[channel] = destination.data;
            imlib_draw_image(&destination, &source, 0, 0, c->x_scale, c->y_scale, &roi, -1, c->alpha, NULL, c->alpha_palette, hint, NULL, NULL, NULL, NULL);
        }
        for (uint32_t y = 0; y < d->height; ++y) {
            for (uint32_t x = 0; x < d->width; ++x) {
                size_t i = (size_t)y * d->width + x;
                uint32_t pixel = ((uint32_t)planes[0][i] << 16) | ((uint32_t)planes[1][i] << 8) | planes[2][i];
                evl_image_write_native(d, x, y, transform_mask(r, x, y) ? pixel : 0);
            }
        }
    } else {
        image_t source = stage_rgb565(scope, r->source, r->in_place);
        esp_vision_libs_pixel_format_t format = d->format == ESP_VISION_LIBS_RGB888 ? ESP_VISION_LIBS_RGB565_LE : d->format;
        image_t destination = {.w = d->width, .h = d->height, .pixfmt = evl_image_pixformat(format)};
        size_t bytes = evl_image_row_bytes(d->width, format) * d->height;
        destination.data = fb_alloc0(bytes, 0);
        imlib_draw_image(&destination, &source, 0, 0, c->x_scale, c->y_scale, &roi, c->rgb_channel, c->alpha, c->color_palette, c->alpha_palette, hint, NULL, NULL, NULL, NULL);
        esp_vision_libs_image_view_t result = {destination.data, bytes, d->width, d->height, evl_image_row_bytes(d->width, format), format};
        for (uint32_t y = 0; y < d->height; ++y) {
            for (uint32_t x = 0; x < d->width; ++x) {
                uint32_t pixel = evl_image_read_native(&result, x, y);
                if (d->format == ESP_VISION_LIBS_RGB888) {
                    float rgb[3];
                    evl_image_read_rgb(&result, x, y, rgb);
                    pixel = ((uint32_t)rgb[0] << 16) | ((uint32_t)rgb[1] << 8) | (uint32_t)rgb[2];
                }
                evl_image_write_native(d, x, y, transform_mask(r, x, y) ? pixel : 0);
            }
        }
    }
    return ESP_VISION_LIBS_OK;
}

static esp_vision_libs_status_t transform_bayer_roi(esp_vision_libs_context_t context,
                                                    const esp_vision_libs_image_view_t *source,
                                                    rectangle_t roi, esp_vision_libs_image_buffer_t *destination)
{
    if (!evl_image_capacity(destination)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    if (context) {
        const esp_vision_libs_status_t status = evl_context_enter(context);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
        if (evl_context_overlaps(context, source->data, source->size_bytes) ||
                evl_context_overlaps(context, destination->data, destination->capacity_bytes)) {
            evl_context_leave(context);
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    const image_t native_source = {
        .w = source->width, .h = source->height,
        .pixfmt = evl_image_pixformat(source->format), .data = (void *)source->data,
    };
    uint64_t last_yield = evl_port_now_us();
    for (int y = 0; y < roi.h; y += 8) {
        rectangle_t rows = {.x = roi.x, .y = roi.y + y, .w = roi.w, .h = IM_MIN(8, roi.h - y)};
        image_t native_destination = {
            .w = destination->stride_bytes / sizeof(uint16_t), .h = rows.h, .pixfmt = PIXFORMAT_RGB565,
            .data = (uint8_t *)destination->data + (size_t)y * destination->stride_bytes,
        };
        evl_native_debayer_rgb565_roi(&native_destination, &native_source, rows);
        if (evl_port_now_us() - last_yield >= UINT64_C(10000)) {
            evl_port_yield();
            last_yield = evl_port_now_us();
        }
    }
    if (context) {
        evl_context_leave(context);
    }
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t evl_image_backend_transform_run(esp_vision_libs_context_t context, transform_op_t op,
                                                         const esp_vision_libs_image_view_t *source, const esp_vision_libs_rect_t *roi, const void *config,
                                                         esp_vision_libs_image_buffer_t *destination)
{
    esp_vision_libs_transform_config_t c = {.x_scale = 1, .y_scale = 1, .interpolation = ESP_VISION_LIBS_NEAREST,
                                            .black_background = true, .aspect = ESP_VISION_LIBS_ASPECT_EXPLICIT, .rgb_channel = -1, .alpha = 255
                                           };
    rectangle_t r = evl_image_roi(source, roi);
    size_t config_size = 0;
    if (op == TRANSFORM_TRANSFORM) {
        c = *(const esp_vision_libs_transform_config_t *)config;
        config_size = sizeof(c);
    } else if (op == TRANSFORM_RESIZE) {
        c.x_scale = (float)destination->width / r.w;
        c.y_scale = (float)destination->height / r.h;
        c.interpolation = ((const esp_vision_libs_resize_config_t *)config)->interpolation;
        config_size = sizeof(esp_vision_libs_resize_config_t);
    } else {
        if (destination->width != (uint32_t)r.w || destination->height != (uint32_t)r.h) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        if (op == TRANSFORM_COLORIZE) {
            const esp_vision_libs_colorize_config_t *palette = config;
            config_size = sizeof(*palette);
            if (source->format > ESP_VISION_LIBS_GRAY8 ||
                    (destination->format != ESP_VISION_LIBS_RGB565_LE && destination->format != ESP_VISION_LIBS_RGB888)) {
                return ESP_VISION_LIBS_UNSUPPORTED;
            }
            c.color_palette = palette->palette;
            c.color_palette_count = palette->palette_count;
        }
    }
    const bool in_place = !context && op == TRANSFORM_TRANSFORM && source->data == destination->data;
    esp_vision_libs_status_t status = evl_image_pair_validate(source, roi, destination, config, config_size, c.mask, in_place);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_image_readonly_alias(destination, c.color_palette, c.color_palette_count * sizeof(uint16_t)) ||
            evl_image_readonly_alias(destination, c.alpha_palette, c.alpha_palette_count)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const bool bayer = source->format >= ESP_VISION_LIBS_BAYER_BGGR8 && source->format <= ESP_VISION_LIBS_BAYER_RGGB8;
    // Keep the legacy x=0 renderer and its original full-width right-edge lane grouping.
    if (bayer && !in_place && destination->format == ESP_VISION_LIBS_RGB565_LE && source->stride_bytes == source->width &&
            r.x > 0 && (uint32_t)(r.x + r.w) < source->width &&
            destination->stride_bytes <= UINT16_MAX &&
            (((uintptr_t)destination->data | destination->stride_bytes) % _Alignof(uint16_t)) == 0 &&
            destination->width == (uint32_t)r.w && destination->height == (uint32_t)r.h &&
            c.x_scale == 1 && c.y_scale == 1 && c.interpolation == ESP_VISION_LIBS_NEAREST &&
            c.aspect == ESP_VISION_LIBS_ASPECT_EXPLICIT && c.black_background && !c.center &&
            c.rgb_channel == -1 && c.alpha == 255 && !c.color_palette && !c.alpha_palette && !c.mask &&
            !c.transpose && !c.mirror_x && !c.mirror_y && !c.extract_channel_first && !c.apply_palette_first) {
        return transform_bayer_roi(context, source, r, destination);
    }
    if (destination->format > ESP_VISION_LIBS_RGB888) {
        bool yuv = source->format >= ESP_VISION_LIBS_YUYV422;
        if (op == TRANSFORM_CONVERT || op == TRANSFORM_COLORIZE || (!bayer && !yuv) || c.x_scale != 1 || c.y_scale != 1 || c.interpolation != ESP_VISION_LIBS_NEAREST || c.rgb_channel != -1 || c.color_palette || c.alpha_palette || c.alpha != 255 || c.mask || (yuv && c.transpose)) {
            return ESP_VISION_LIBS_UNSUPPORTED;
        }
        unsigned sx = r.x + (c.mirror_x ? r.w - 1 : 0), sy = r.y + (c.mirror_y ? r.h - 1 : 0);
        esp_vision_libs_pixel_format_t expected;
        if (bayer) {
            unsigned phase = (source->format - ESP_VISION_LIBS_BAYER_BGGR8) ^ (sx & 1) ^ ((sy & 1) << 1);
            if (c.transpose) {
                phase = ((phase & 1) << 1) | (phase >> 1);
            }
            expected = ESP_VISION_LIBS_BAYER_BGGR8 + phase;
        } else {
            expected = ESP_VISION_LIBS_YUYV422 + ((source->format - ESP_VISION_LIBS_YUYV422) ^ (sx & 1));
        }
        if (destination->format != expected) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        if (!in_place && !c.mirror_x && !c.mirror_y && !c.transpose) {
            if (!evl_image_capacity(destination)) {
                return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
            }
            if (context) {
                status = evl_context_enter(context);
                if (status != ESP_VISION_LIBS_OK) {
                    return status;
                }
                if (evl_context_overlaps(context, source->data, source->size_bytes) ||
                        evl_context_overlaps(context, destination->data, destination->capacity_bytes)) {
                    evl_context_leave(context);
                    return ESP_VISION_LIBS_INVALID_ARGUMENT;
                }
            }
            evl_image_copy_rows(source, r.x, r.y, destination);
            if (context) {
                evl_context_leave(context);
            }
            return ESP_VISION_LIBS_OK;
        }
    }
    if (!evl_area_safe(&c, r.w, r.h, c.x_scale, c.y_scale, destination->width, destination->height,
                       0, 0, op == TRANSFORM_RESIZE)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const size_t source_row = evl_image_row_bytes(source->width, source->format);
    const size_t destination_row = evl_image_row_bytes(destination->width, destination->format);
    const bool direct = !context && !in_place &&
                        (source->format == ESP_VISION_LIBS_GRAY8 || source->format == ESP_VISION_LIBS_RGB565_LE) &&
                        source->format == destination->format && source->stride_bytes == source_row &&
                        destination->stride_bytes == destination_row &&
                        (source->format == ESP_VISION_LIBS_GRAY8 ||
                         !(((uintptr_t)source->data | (uintptr_t)destination->data) % _Alignof(uint16_t))) &&
                        c.aspect == ESP_VISION_LIBS_ASPECT_EXPLICIT && !c.center &&
                        (uint32_t)floorf(r.w * c.x_scale) == destination->width &&
                        (uint32_t)floorf(r.h * c.y_scale) == destination->height &&
                        c.rgb_channel == -1 && c.alpha == 255 &&
                        !c.mask && !c.color_palette && !c.alpha_palette && !c.transpose && !c.mirror_x && !c.mirror_y;
    transform_request_t request = {source, roi, c, destination, op == TRANSFORM_RESIZE, direct, in_place};
    if (context) {
        return evl_native_execute(context, transform_execute, &request);
    }
    size_t workspace;
    if (direct) {
        if (!evl_native_scratch_bound(destination_row, &workspace)) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
    } else {
        const size_t source_bytes = source_row * source->height;
        const size_t destination_bytes = destination_row * destination->height;
        const size_t overhead = 512 * 1024;
        if (destination_bytes > (SIZE_MAX - overhead) / 2 ||
                source_bytes > (SIZE_MAX - overhead - destination_bytes * 2) / 4) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        workspace = source_bytes * 4 + destination_bytes * 2 + overhead;
    }
    return evl_native_execute_temporary(workspace, direct, transform_execute, &request);
}
