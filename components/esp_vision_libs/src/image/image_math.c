/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"
#if defined(ESP_PLATFORM)
#include "sdkconfig.h"
#endif
#include "validation_image.h"
#if defined(ESP_VISION_LIBS_USE_PPA_BLEND)
#include "evl_ppa.h"
#endif

#include <string.h>

#if defined(ESP_VISION_LIBS_RISCV_PIE_DRAW_COMPOSITE)
void evl_pie_gray8_composite_blocks(uint8_t *dst, const uint8_t *src, size_t pixels,
                                    unsigned alpha, unsigned background);
#endif

static inline unsigned draw_rgb565_pixel(unsigned source, unsigned destination, unsigned alpha, unsigned background)
{
    /* The weighted blue field fits below bit 11, so red and blue can share a multiply. */
    const unsigned rb = (source & 0xf81fU) * alpha + (destination & 0xf81fU) * background;
    const unsigned g = (source & 0x07e0U) * alpha + (destination & 0x07e0U) * background;
    return ((rb >> 5) & 0xf81fU) | ((g >> 5) & 0x07e0U);
}

typedef struct {
    int start;
    int count;
    int delta;
    uint32_t phase;
    uint32_t step;
} indexed_axis_t;

static indexed_axis_t indexed_axis(int position, int canvas, int origin, int length, float scale, bool mirror)
{
    // Match imlib's Q16 phase at the clipping boundary. Rounding a clipped
    // offset once differs from repeatedly adding the truncated step.
    int scaled = (int)(length * scale);
    int left = position < 0 ? 0 : position;
    int right = position + scaled;
    if (right > canvas) {
        right = canvas;
    }
    if (right <= left) {
        return (indexed_axis_t) {
            0
        };
    }
    int count = right - left;
    int skipped = left - position;
    if (mirror) {
        int limit = scaled - count;
        skipped = left < limit ? left : limit;
    }
    return (indexed_axis_t) {
        .start = mirror ? right - 1 : left, .count = count, .delta = mirror ? -1 : 1,
        .phase = ((uint32_t)origin << 16) + (uint32_t)((skipped * 65536.0f) / scale),
        .step = (uint32_t)(65536.0f / scale),
    };
}

bool evl_image_draw_indexed(const esp_vision_libs_operand_t *operand, const esp_vision_libs_math_config_t *config,
                            esp_vision_libs_image_buffer_t *dst, bool render)
{
    const esp_vision_libs_transform_config_t *c = &config->transform;
    const esp_vision_libs_image_view_t *src = operand->image;
    if (operand->kind != ESP_VISION_LIBS_OPERAND_IMAGE || src->format != ESP_VISION_LIBS_GRAY8 ||
            dst->format != ESP_VISION_LIBS_RGB565_LE || !c->color_palette || !c->alpha_palette ||
            c->interpolation != ESP_VISION_LIBS_NEAREST || c->aspect != ESP_VISION_LIBS_ASPECT_EXPLICIT ||
            c->center || c->transpose || c->mask || c->rgb_channel != -1 ||
            c->apply_palette_first || c->extract_channel_first) {
        return false;
    }
    if (!c->alpha) {
        return true;
    }
    const esp_vision_libs_rect_t *roi = config->source_roi;
    const indexed_axis_t x = indexed_axis(config->x, dst->width, roi ? roi->x : 0,
                                          roi ? roi->width : (int)src->width, c->x_scale, c->mirror_x);
    const indexed_axis_t y = indexed_axis(config->y, dst->height, roi ? roi->y : 0,
                                          roi ? roi->height : (int)src->height, c->y_scale, c->mirror_y);
    if (!x.count || !y.count) {
        return true;
    }
    // Check the last sample before the first write. Both axes are monotone.
    if (((x.phase + (uint64_t)(x.count - 1) * x.step) >> 16) >= (roi ? (uint32_t)(roi->x + roi->width) : src->width) ||
            ((y.phase + (uint64_t)(y.count - 1) * y.step) >> 16) >= (roi ? (uint32_t)(roi->y + roi->height) : src->height)) {
        return false;
    }

    if (!render) {
        return true;
    }
    // Round global alpha to 0..256, quantize to five bits, then apply the
    // palette. Rounding only once would change partially transparent edges.
    uint8_t weights[256];
    unsigned opacity = (c->alpha + (c->alpha >= 128)) >> 3;
    unsigned nonzero = 0;
    for (unsigned i = 0; i < 256; ++i) {
        nonzero |= c->alpha_palette[i];
        weights[i] = (opacity * c->alpha_palette[i] + 127) / 255;
    }
    if (!nonzero) {
        return true;
    }
    uint64_t last_yield = evl_port_now_us();
    uint32_t sy = y.phase;
    for (int line = 0, dy = y.start; line < y.count; ++line, dy += y.delta, sy += y.step) {
        const uint8_t *input = (const uint8_t *)src->data + (sy >> 16) * src->stride_bytes;
        uint8_t *row = (uint8_t *)dst->data + dy * dst->stride_bytes;
        uint32_t sx = x.phase;
        for (int col = 0, dx = x.start; col < x.count; ++col, dx += x.delta, sx += x.step) {
            unsigned index = input[sx >> 16];
            unsigned alpha = weights[index];
            if (!alpha && !c->black_background) {
                continue;
            }
            uint8_t *pixel = row + dx * 2;
            unsigned color = c->color_palette[index];
            if (alpha != 32) {
                unsigned bg = c->black_background ? 0 : pixel[0] | ((unsigned)pixel[1] << 8);
                color = draw_rgb565_pixel(color, bg, alpha, 32 - alpha);
            }
            pixel[0] = color;
            pixel[1] = color >> 8;
        }
        if (evl_port_now_us() - last_yield >= UINT64_C(10000)) {
            evl_port_yield();
            last_yield = evl_port_now_us();
        }
    }
    return true;
}

static void draw_composite_span(uint8_t *dst, const uint8_t *src, size_t pixels, size_t step,
                                unsigned alpha, unsigned background, bool pie)
{
#if !defined(ESP_VISION_LIBS_RISCV_PIE_DRAW_COMPOSITE)
    (void)pie;
#endif
    if (alpha == 256) {
        memcpy(dst, src, pixels * step);
        return;
    }
    if (step == 1) {
#if defined(ESP_VISION_LIBS_RISCV_PIE_DRAW_COMPOSITE)
#if CONFIG_IDF_TARGET_ESP32S31
        // Matching row offsets can share a scalar prefix before the first vector.
        if (pie && pixels >= 80 && !(((uintptr_t)src ^ (uintptr_t)dst) & 15U)) {
            const size_t prefix = (16U - ((uintptr_t)dst & 15U)) & 15U;
            for (size_t x = 0; x < prefix; ++x) {
                dst[x] = (src[x] * alpha + dst[x] * background) >> 8;
            }
            dst += prefix;
            src += prefix;
            pixels -= prefix;
        }
#endif
        if (pie && pixels >= 64 && !(((uintptr_t)dst | (uintptr_t)src) & 15U)) {
            const size_t vector_pixels = pixels & ~(size_t)15;
            evl_pie_gray8_composite_blocks(dst, src, vector_pixels, alpha, background);
            dst += vector_pixels;
            src += vector_pixels;
            pixels -= vector_pixels;
        }
#endif
        if (background) {
            for (size_t x = 0; x < pixels; ++x) {
                dst[x] = (src[x] * alpha + dst[x] * background) >> 8;
            }
        } else {
            for (size_t x = 0; x < pixels; ++x) {
                dst[x] = (src[x] * alpha) >> 8;
            }
        }
        return;
    }
    for (size_t x = 0; x < pixels; ++x, src += 2, dst += 2) {
        const unsigned pixel = src[0] | (unsigned)src[1] << 8;
        const unsigned previous = background ? (dst[0] | (unsigned)dst[1] << 8) : 0;
        const unsigned output = draw_rgb565_pixel(pixel, previous, alpha >> 3, background);
        dst[0] = output;
        dst[1] = output >> 8;
    }
}

esp_vision_libs_status_t evl_image_draw_composite(
    esp_vision_libs_context_t context, const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config, esp_vision_libs_image_buffer_t *dst,
    uint32_t width, uint32_t height)
{
    const esp_vision_libs_transform_config_t *c = &config->transform;
    const esp_vision_libs_image_view_t *src = operand->image;
    const bool rgb565 = dst->format == ESP_VISION_LIBS_RGB565_LE;
    if (operand->kind != ESP_VISION_LIBS_OPERAND_IMAGE || src->format != dst->format ||
            (!rgb565 && dst->format != ESP_VISION_LIBS_GRAY8) ||
            c->x_scale != 1 || c->y_scale != 1 || c->aspect != ESP_VISION_LIBS_ASPECT_EXPLICIT ||
            c->mirror_x || c->mirror_y || c->transpose || c->center || c->color_palette || c->alpha_palette ||
            c->rgb_channel != -1 || c->extract_channel_first || c->apply_palette_first) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    esp_vision_libs_status_t status = context ? evl_context_enter(context) : ESP_VISION_LIBS_OK;
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!evl_image_capacity(dst)) {
        status = ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    } else if (context && evl_context_overlaps(context, dst->data, dst->capacity_bytes)) {
        status = ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const int x = config->x, y = config->y;
    const int left = x > 0 ? x : 0, top = y > 0 ? y : 0;
    const int end_x = x + (int)width, end_y = y + (int)height;
    const int right = end_x < (int)dst->width ? end_x : (int)dst->width;
    const int bottom = end_y < (int)dst->height ? end_y : (int)dst->height;
    if (status == ESP_VISION_LIBS_OK && c->alpha && left < right && top < bottom) {
        const size_t step = rgb565 ? 2 : 1;
        const unsigned alpha = c->alpha + (c->alpha >= 128);
        const unsigned inverse = rgb565 ? 32 - (alpha >> 3) : 256 - alpha;
        const unsigned background = c->black_background ? 0 : inverse;
        const esp_vision_libs_rect_t *roi = config->source_roi;
        const int sx = left - x + (roi ? roi->x : 0);
        const int sy = top - y + (roi ? roi->y : 0);
#if defined(ESP_VISION_LIBS_USE_PPA_BLEND)
        if (rgb565 && c->alpha == 255 && !c->mask && c->interpolation == ESP_VISION_LIBS_NEAREST &&
                (!context || !evl_context_overlaps(context, src->data, src->size_bytes))) {
            const esp_vision_libs_status_t ppa = evl_ppa_try_blend(context, src, dst,
                                                                   sx, sy, left, top, right - left, bottom - top);
            if (ppa != ESP_VISION_LIBS_UNSUPPORTED) {
                if (context) {
                    evl_context_leave(context);
                }
                return ppa;
            }
        }
#endif
#if defined(ESP_VISION_LIBS_RISCV_PIE_COPY)
        const size_t copy_bytes = (size_t)(right - left) * 2;
        const bool copy = rgb565 && alpha == 256 && !c->mask &&
                          evl_pie_copy_allowed((const uint8_t *)src->data + sx * 2, (uint8_t *)dst->data + left * 2,
                                               src->stride_bytes, dst->stride_bytes, copy_bytes);
#endif
        bool pie = false;
#if defined(ESP_VISION_LIBS_RISCV_PIE_DRAW_COMPOSITE)
        pie = !rgb565 && background && right - left >= 64 && evl_pie_task_allowed();
#endif
#if CONFIG_IDF_TARGET_ESP32S31
        // Coalesce complete rows, limiting each copy to keep the yield checks responsive.
        const size_t row_bytes = (size_t)(right - left) * step;
        const bool contiguous = alpha == 256 && !sx && !left &&
                                src->stride_bytes == row_bytes && dst->stride_bytes == row_bytes;
#endif
        uint64_t last_yield = evl_port_now_us();
        for (int row = top; row < bottom; ++row) {
            const uint8_t *input = (const uint8_t *)src->data + (size_t)(sy + row - top) * src->stride_bytes;
            uint8_t *output = (uint8_t *)dst->data + (size_t)row * dst->stride_bytes;
            if (c->mask) {
                /* Coalesce consecutive selected pixels and never read the source for a skipped span. */
                int start = left;
                while (start < right) {
                    while (start < right && !evl_image_mask_pixel(c->mask, start, row)) {
                        ++start;
                    }
                    int end = start;
                    while (end < right && evl_image_mask_pixel(c->mask, end, row)) {
                        ++end;
                    }
                    if (end > start) {
                        draw_composite_span(output + (size_t)start * step,
                                            input + (size_t)(sx + start - left) * step,
                                            (size_t)(end - start), step, alpha, background, pie);
                    }
                    start = end;
                }
#if CONFIG_IDF_TARGET_ESP32S31
            } else if (contiguous) {
                const size_t cap = (32U * 1024U) / row_bytes;
                const size_t remaining = bottom - row;
                const size_t rows = !cap ? 1 : (remaining < cap ? remaining : cap);
                memcpy(output, input, rows * row_bytes);
                row += (int)rows - 1;
#endif
#if defined(ESP_VISION_LIBS_RISCV_PIE_COPY)
            } else if (copy) {
                evl_pie_copy_row(input + (size_t)sx * 2, output + (size_t)left * 2, copy_bytes);
#endif
            } else {
                draw_composite_span(output + (size_t)left * step, input + (size_t)sx * step,
                                    (size_t)(right - left), step, alpha, background, pie);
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

static esp_vision_libs_status_t image_math_validate(
    const esp_vision_libs_image_view_t *source, const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config, esp_vision_libs_image_buffer_t *destination)
{
    const esp_vision_libs_transform_config_t *c = &config->transform;
    if (source->width != destination->width || source->height != destination->height || source->format != destination->format) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_pair(source, NULL, destination, config, sizeof(*config), c->mask, true);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_image_readonly_alias(destination, operand, sizeof(*operand)) ||
            evl_image_readonly_alias(destination, config->source_roi, sizeof(*config->source_roi)) ||
            evl_image_readonly_alias(destination, c->color_palette, c->color_palette_count * sizeof(uint16_t)) ||
            evl_image_readonly_alias(destination, c->alpha_palette, c->alpha_palette_count) ||
            (operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE && (evl_image_readonly_alias(destination, operand->image, sizeof(*operand->image)) ||
                                                                evl_image_readonly_alias(destination, operand->image->data, operand->image->size_bytes)))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return ESP_VISION_LIBS_OK;
}

static esp_vision_libs_status_t image_math_run(
    esp_vision_libs_context_t context, math_op_t op, const esp_vision_libs_image_view_t *source, const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config, esp_vision_libs_image_buffer_t *destination)
{
    esp_vision_libs_status_t status = image_math_validate(source, operand, config, destination);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    status = evl_image_pointwise_math(context, op, source, operand, config, destination);
    if (status != ESP_VISION_LIBS_UNSUPPORTED || (!context && op != MATH_DRAW)) {
        return status;
    }
    return evl_image_backend_math_run(context, op, source, operand, config, destination);
}

esp_vision_libs_status_t esp_vision_libs_image_and(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_operand(operand) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_transform(&config->transform, source->width, source->height) &&
            (!config->source_roi || (operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE && evl_api_roi(config->source_roi, operand->image->width, operand->image->height))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return image_math_run(context, MATH_AND, source, operand, config, destination);
}

esp_vision_libs_status_t esp_vision_libs_image_nand(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_operand(operand) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_transform(&config->transform, source->width, source->height) &&
            (!config->source_roi || (operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE && evl_api_roi(config->source_roi, operand->image->width, operand->image->height))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return image_math_run(context, MATH_NAND, source, operand, config, destination);
}

esp_vision_libs_status_t esp_vision_libs_image_or(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_operand(operand) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_transform(&config->transform, source->width, source->height) &&
            (!config->source_roi || (operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE && evl_api_roi(config->source_roi, operand->image->width, operand->image->height))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return image_math_run(context, MATH_OR, source, operand, config, destination);
}

esp_vision_libs_status_t esp_vision_libs_image_nor(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_operand(operand) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_transform(&config->transform, source->width, source->height) &&
            (!config->source_roi || (operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE && evl_api_roi(config->source_roi, operand->image->width, operand->image->height))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return image_math_run(context, MATH_NOR, source, operand, config, destination);
}

esp_vision_libs_status_t esp_vision_libs_image_xor(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_operand(operand) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_transform(&config->transform, source->width, source->height) &&
            (!config->source_roi || (operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE && evl_api_roi(config->source_roi, operand->image->width, operand->image->height))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return image_math_run(context, MATH_XOR, source, operand, config, destination);
}

esp_vision_libs_status_t esp_vision_libs_image_xnor(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_operand(operand) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_transform(&config->transform, source->width, source->height) &&
            (!config->source_roi || (operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE && evl_api_roi(config->source_roi, operand->image->width, operand->image->height))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return image_math_run(context, MATH_XNOR, source, operand, config, destination);
}

esp_vision_libs_status_t esp_vision_libs_image_add(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_operand(operand) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_transform(&config->transform, source->width, source->height) &&
            (!config->source_roi || (operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE && evl_api_roi(config->source_roi, operand->image->width, operand->image->height))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return image_math_run(context, MATH_ADD, source, operand, config, destination);
}

esp_vision_libs_status_t esp_vision_libs_image_sub(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_operand(operand) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_transform(&config->transform, source->width, source->height) &&
            (!config->source_roi || (operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE && evl_api_roi(config->source_roi, operand->image->width, operand->image->height))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return image_math_run(context, MATH_SUB, source, operand, config, destination);
}

esp_vision_libs_status_t esp_vision_libs_image_rsub(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_operand(operand) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_transform(&config->transform, source->width, source->height) &&
            (!config->source_roi || (operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE && evl_api_roi(config->source_roi, operand->image->width, operand->image->height))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return image_math_run(context, MATH_RSUB, source, operand, config, destination);
}

esp_vision_libs_status_t esp_vision_libs_image_min(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_operand(operand) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_transform(&config->transform, source->width, source->height) &&
            (!config->source_roi || (operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE && evl_api_roi(config->source_roi, operand->image->width, operand->image->height))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return image_math_run(context, MATH_MIN, source, operand, config, destination);
}

esp_vision_libs_status_t esp_vision_libs_image_max(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_operand(operand) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_transform(&config->transform, source->width, source->height) &&
            (!config->source_roi || (operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE && evl_api_roi(config->source_roi, operand->image->width, operand->image->height))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return image_math_run(context, MATH_MAX, source, operand, config, destination);
}

esp_vision_libs_status_t esp_vision_libs_image_difference(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_operand(operand) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_transform(&config->transform, source->width, source->height) &&
            (!config->source_roi || (operand->kind == ESP_VISION_LIBS_OPERAND_IMAGE && evl_api_roi(config->source_roi, operand->image->width, operand->image->height))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return image_math_run(context, MATH_DIFFERENCE, source, operand, config, destination);
}

static esp_vision_libs_status_t draw_image_validate(
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_operand_t *source,
    esp_vision_libs_point_t position,
    const esp_vision_libs_rect_t *source_roi,
    const esp_vision_libs_transform_config_t *config,
    esp_vision_libs_image_view_t *base,
    esp_vision_libs_math_config_t *params)
{
    if (!(evl_api_destination(image) &&
            evl_api_operand(source) &&
            (!source_roi || (source->kind == ESP_VISION_LIBS_OPERAND_IMAGE && evl_api_roi(source_roi, source->image->width, source->image->height))) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_transform(config, image->width, image->height)) ||
            evl_image_readonly_alias(image, config, sizeof(*config))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *base = (esp_vision_libs_image_view_t) {
        image->data, image->capacity_bytes, image->width, image->height, image->stride_bytes, image->format
    };
    *params = (esp_vision_libs_math_config_t) {
        .x = position.x, .y = position.y, .source_roi = source_roi, .transform = *config
    };
    return image_math_validate(base, source, params, image);
}

esp_vision_libs_status_t esp_vision_libs_draw_image_workspace(
    const esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_operand_t *source,
    esp_vision_libs_point_t position,
    const esp_vision_libs_rect_t *source_roi,
    const esp_vision_libs_transform_config_t *config,
    size_t *workspace_bytes)
{
    if (!evl_api_destination(image) || !evl_api_array(workspace_bytes, 1, sizeof(*workspace_bytes)) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), image, sizeof(*image)) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), image->data, image->capacity_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_image_buffer_t destination = *image;
    esp_vision_libs_image_view_t base;
    esp_vision_libs_math_config_t params;
    const esp_vision_libs_status_t status = draw_image_validate(&destination, source, position, source_roi,
                                                                config, &base, &params);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), source, sizeof(*source)) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), source_roi, source_roi ? sizeof(*source_roi) : 0) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), config, sizeof(*config)) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), config->color_palette,
                            config->color_palette_count * sizeof(*config->color_palette)) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), config->alpha_palette, config->alpha_palette_count) ||
            (source->kind == ESP_VISION_LIBS_OPERAND_IMAGE &&
             (evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), source->image, sizeof(*source->image)) ||
              evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), source->image->data, source->image->size_bytes)))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_image_backend_draw_image_workspace(&base, source, &params, &destination, workspace_bytes);
}

esp_vision_libs_status_t esp_vision_libs_draw_image(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_operand_t *source,
    esp_vision_libs_point_t position,
    const esp_vision_libs_rect_t *source_roi,
    const esp_vision_libs_transform_config_t *config)
{
    esp_vision_libs_image_view_t base;
    esp_vision_libs_math_config_t params;
    const esp_vision_libs_status_t status = draw_image_validate(image, source, position, source_roi,
                                                                config, &base, &params);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    const esp_vision_libs_status_t fast = evl_image_pointwise_math(context, MATH_DRAW, &base, source, &params, image);
    if (fast != ESP_VISION_LIBS_UNSUPPORTED) {
        return fast;
    }
    return evl_image_backend_math_run(context, MATH_DRAW, &base, source, &params, image);
}
