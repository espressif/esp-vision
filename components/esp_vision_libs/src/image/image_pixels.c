/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_image.h"
#include "validation_image.h"
#include "image_backend.h"

#include <string.h>

uint32_t evl_image_read_native(const esp_vision_libs_image_view_t *v, uint32_t x, uint32_t y)
{
    const uint8_t *p = (const uint8_t *)v->data + y * v->stride_bytes;
    switch (v->format) {
    case ESP_VISION_LIBS_GRAY1:
        return (p[(x / 32) * 4 + (x % 32) / 8] >> (x % 8)) & 1;
    case ESP_VISION_LIBS_RGB888:
        return ((uint32_t)p[x * 3] << 16) | ((uint32_t)p[x * 3 + 1] << 8) | p[x * 3 + 2];
    case ESP_VISION_LIBS_RGB565_LE:
    case ESP_VISION_LIBS_YUYV422:
    case ESP_VISION_LIBS_YVYU422:
        return p[x * 2] | ((uint32_t)p[x * 2 + 1] << 8);
    default:
        return p[x];
    }
}

bool evl_image_mask_pixel(const esp_vision_libs_image_view_t *mask, int x, int y)
{
    const uint32_t pixel = evl_image_read_native(mask, x, y);
    switch (mask->format) {
    case ESP_VISION_LIBS_GRAY1:
        return pixel != 0;
    case ESP_VISION_LIBS_GRAY8:
        return pixel > 127;
    case ESP_VISION_LIBS_RGB565_LE: {
        const unsigned r = (pixel >> 8) & 248;
        const unsigned g = (pixel >> 3) & 252;
        const unsigned b = (pixel << 3) & 248;
        const unsigned weighted = 38 * (r | (r >> 5)) + 75 * (g | (g >> 6)) + 15 * (b | (b >> 5));
        return weighted >= 128 * 128;
    }
    default:
        return false;
    }
}

void evl_image_write_native(esp_vision_libs_image_buffer_t *v, uint32_t x, uint32_t y, uint32_t pixel)
{
    uint8_t *p = (uint8_t *)v->data + y * v->stride_bytes;
    switch (v->format) {
    case ESP_VISION_LIBS_GRAY1:
        p[(x / 32) * 4 + (x % 32) / 8] = (p[(x / 32) * 4 + (x % 32) / 8] & ~(1U << (x % 8))) | ((pixel & 1U) << (x % 8));
        break;
    case ESP_VISION_LIBS_RGB888:
        p[x * 3] = pixel >> 16;
        p[x * 3 + 1] = pixel >> 8;
        p[x * 3 + 2] = pixel;
        break;
    case ESP_VISION_LIBS_RGB565_LE:
    case ESP_VISION_LIBS_YUYV422:
    case ESP_VISION_LIBS_YVYU422:
        p[x * 2] = pixel;
        p[x * 2 + 1] = pixel >> 8;
        break;
    default:
        p[x] = pixel;
        break;
    }
}
void evl_image_read_rgb(const esp_vision_libs_image_view_t *view, uint32_t x, uint32_t y, float rgb[3])
{
    evl_image_backend_read_rgb(view, x, y, rgb);
}

esp_vision_libs_status_t esp_vision_libs_color_convert(const esp_vision_libs_color_value_t *source,
                                                       esp_vision_libs_color_space_t space, esp_vision_libs_color_value_t *out)
{
    if (!evl_api_array(source, 1, sizeof(*source)) || !evl_api_array(out, 1, sizeof(*out)) || !evl_api_color(source) || !evl_api_enum(space, ESP_VISION_LIBS_COLOR_YUV) ||
            evl_api_overlap(source, sizeof(*source), out, sizeof(*out))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    evl_image_backend_color_convert(source, space, out);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_libs_image_get_pixel(const esp_vision_libs_image_view_t *v,
                                                         int32_t x, int32_t y, esp_vision_libs_pixel_t *out)
{
    if (!evl_api_image(v) || !evl_api_array(out, 1, sizeof(*out)) || x < 0 || y < 0 || (uint32_t)x >= v->width || (uint32_t)y >= v->height ||
            evl_api_overlap(v, sizeof(*v), out, sizeof(*out)) || evl_api_overlap(v->data, v->size_bytes, out, sizeof(*out))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    out->native_value = evl_image_read_native(v, x, y);
    out->rgb_valid = v->format < ESP_VISION_LIBS_BAYER_BGGR8 || v->format >= ESP_VISION_LIBS_YUYV422;
    if (out->rgb_valid) {
        float rgb[3];
        evl_image_read_rgb(v, x, y, rgb);
        out->rgb = (esp_vision_libs_color_t) {
            rgb[0], rgb[1], rgb[2]
        };
    }
    return ESP_VISION_LIBS_OK;
}
esp_vision_libs_status_t esp_vision_libs_image_set_pixel(esp_vision_libs_image_buffer_t *v,
                                                         int32_t x, int32_t y, uint32_t pixel)
{
    size_t required = 0;
    if (!evl_api_destination(v) || x < 0 || y < 0 || (uint32_t)x >= v->width || (uint32_t)y >= v->height) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    evl_api_layout(v->width, v->height, v->stride_bytes, v->format, &required);
    if (v->capacity_bytes < required) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    evl_image_write_native(v, x, y, pixel);
    return ESP_VISION_LIBS_OK;
}

static void copy_bitmap_row(const uint8_t *in, uint8_t *out, uint32_t width, unsigned shift)
{
    const size_t bytes = width / 8;
    const unsigned tail = width % 8;
    if (shift == 0) {
        memcpy(out, in, bytes);
    } else {
        for (size_t byte = 0; byte < bytes; ++byte) {
            out[byte] = (in[byte] >> shift) | (in[byte + 1] << (8 - shift));
        }
    }
    if (tail) {
        unsigned bits = in[bytes] >> shift;
        if (shift + tail > 8) {
            bits |= in[bytes + 1] << (8 - shift);
        }
        const unsigned mask = (1U << tail) - 1;
        out[bytes] = (out[bytes] & ~mask) | (bits & mask);
    }
}

void evl_image_copy_rows(const esp_vision_libs_image_view_t *source, uint32_t x, uint32_t y,
                         esp_vision_libs_image_buffer_t *destination)
{
    const bool bitmap = source->format == ESP_VISION_LIBS_GRAY1;
    const size_t row_bytes = evl_image_row_bytes(destination->width, destination->format);
    const size_t offset = bitmap ? x / 8 : evl_image_row_bytes(x, source->format);
    const uint8_t *in = (const uint8_t *)source->data + (size_t)y * source->stride_bytes + offset;
    uint8_t *out = destination->data;
    const bool tight_bitmap = !bitmap || destination->width % 32 == 0;
    if (!x && tight_bitmap && source->stride_bytes == row_bytes && destination->stride_bytes == row_bytes) {
        memcpy(out, in, row_bytes * destination->height);
        return;
    }
    for (uint32_t row = 0; row < destination->height; ++row) {
        const uint8_t *src_row = in + (size_t)row * source->stride_bytes;
        uint8_t *dst_row = out + (size_t)row * destination->stride_bytes;
        if (bitmap) {
            copy_bitmap_row(src_row, dst_row, destination->width, x % 8);
        } else {
            memcpy(dst_row, src_row, row_bytes);
        }
    }
}

static esp_vision_libs_status_t copy_crop(esp_vision_libs_context_t context,
                                          const esp_vision_libs_image_view_t *source, const esp_vision_libs_rect_t *roi,
                                          esp_vision_libs_image_buffer_t *destination, bool copy)
{
    if (!context || !evl_api_image(source) || !evl_api_destination(destination) || !evl_api_roi(roi, source->width, source->height)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_rect_t r = roi ? *roi : (esp_vision_libs_rect_t) {
        0, 0, source->width, source->height
    };
    esp_vision_libs_pixel_format_t format = source->format;
    if (format >= ESP_VISION_LIBS_BAYER_BGGR8 && format <= ESP_VISION_LIBS_BAYER_RGGB8) {
        format = ESP_VISION_LIBS_BAYER_BGGR8 + ((format - ESP_VISION_LIBS_BAYER_BGGR8) ^ (r.x & 1) ^ ((r.y & 1) << 1));
    } else if (format >= ESP_VISION_LIBS_YUYV422) {
        format = ESP_VISION_LIBS_YUYV422 + ((format - ESP_VISION_LIBS_YUYV422) ^ (r.x & 1));
    }
    if (destination->width != (uint32_t)r.width || destination->height != (uint32_t)r.height || destination->format != format) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    bool same = copy && source->data == destination->data && source->stride_bytes == destination->stride_bytes;
    if ((!same && evl_api_overlap(source->data, source->size_bytes, destination->data, destination->capacity_bytes)) ||
            evl_api_overlap(source, sizeof(*source), destination->data, destination->capacity_bytes) ||
            evl_api_overlap(destination, sizeof(*destination), source->data, source->size_bytes) ||
            (roi && evl_api_overlap(roi, sizeof(*roi), destination->data, destination->capacity_bytes))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    size_t required = 0;
    evl_api_layout(destination->width, destination->height, destination->stride_bytes, destination->format, &required);
    if (destination->capacity_bytes < required) {
        status = ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    } else if (!same) {
        evl_image_copy_rows(source, r.x, r.y, destination);
    }
    evl_context_leave(context);
    return status;
}
esp_vision_libs_status_t esp_vision_libs_image_copy(esp_vision_libs_context_t context,
                                                    const esp_vision_libs_image_view_t *source, esp_vision_libs_image_buffer_t *destination)
{
    return copy_crop(context, source, NULL, destination, true);
}
esp_vision_libs_status_t esp_vision_libs_image_crop(esp_vision_libs_context_t context,
                                                    const esp_vision_libs_image_view_t *source, const esp_vision_libs_rect_t *roi, esp_vision_libs_image_buffer_t *destination)
{
    return copy_crop(context, source, roi, destination, false);
}
