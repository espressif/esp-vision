/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_image_internal.h"

pixformat_t evl_image_pixformat(esp_vision_libs_pixel_format_t format)
{
    static const pixformat_t formats[] = {PIXFORMAT_BINARY, PIXFORMAT_GRAYSCALE, PIXFORMAT_RGB565, 0,
                                          PIXFORMAT_BAYER_BGGR, PIXFORMAT_BAYER_GBRG, PIXFORMAT_BAYER_GRBG, PIXFORMAT_BAYER_RGGB, PIXFORMAT_YUV422, PIXFORMAT_YVU422
                                         };
    return formats[format];
}
image_t evl_image_stage(const esp_vision_libs_image_view_t *view)
{
    size_t row = evl_image_row_bytes(view->width, view->format);
    size_t bytes = row * view->height;
    if (bytes > UINT32_MAX || view->format == ESP_VISION_LIBS_RGB888) {
        evl_native_fail(ESP_VISION_LIBS_UNSUPPORTED);
    }
    image_t image = {.w = view->width, .h = view->height, .pixfmt = evl_image_pixformat(view->format)};
    image.data = fb_alloc(bytes, FB_ALLOC_NO_HINT);
    for (uint32_t y = 0; y < view->height; ++y) {
        memcpy(image.data + y * row, (const uint8_t *)view->data + y * view->stride_bytes, row);
    }
    return image;
}
bool evl_image_is_packed(const esp_vision_libs_image_view_t *view)
{
    size_t alignment = view->format == ESP_VISION_LIBS_GRAY1 ? 4 :
                       view->format == ESP_VISION_LIBS_RGB565_LE ? 2 : 1;
    return view->format <= ESP_VISION_LIBS_RGB565_LE &&
           view->stride_bytes == evl_image_row_bytes(view->width, view->format) &&
           !((uintptr_t)view->data % alignment);
}

image_t evl_image_borrow_or_stage(esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *view)
{
    if (evl_image_is_packed(view) &&
            !evl_context_overlaps(context, view->data, view->size_bytes)) {
        return (image_t) {
            .w = view->width, .h = view->height, .pixfmt = evl_image_pixformat(view->format),
            .data = (uint8_t *)view->data
        };
    }
    return evl_image_stage(view);
}
image_t evl_image_stage_buffer(const esp_vision_libs_image_buffer_t *buffer)
{
    esp_vision_libs_image_view_t view = {buffer->data, buffer->capacity_bytes, buffer->width, buffer->height, buffer->stride_bytes, buffer->format};
    return evl_image_stage(&view);
}
void evl_image_commit(const image_t *native, esp_vision_libs_image_buffer_t *buffer, const esp_vision_libs_rect_t *roi)
{
    esp_vision_libs_rect_t r = roi ? *roi : (esp_vision_libs_rect_t) {
        0, 0, buffer->width, buffer->height
    };
    esp_vision_libs_image_view_t view = {native->data, evl_image_row_bytes(buffer->width, buffer->format)*buffer->height,
                                         buffer->width, buffer->height, evl_image_row_bytes(buffer->width, buffer->format), buffer->format
                                        };
    const bool rgb565_rows = native->pixfmt == PIXFORMAT_RGB565 && buffer->format == ESP_VISION_LIBS_RGB565_LE;
    // Overlapping GRAY8 spans keep the existing pixel-wise traversal order.
    const bool gray8_rows = native->pixfmt == PIXFORMAT_GRAYSCALE && buffer->format == ESP_VISION_LIBS_GRAY8 &&
                            !evl_api_overlap(native->data, view.size_bytes, buffer->data, buffer->capacity_bytes);
    if (rgb565_rows || gray8_rows) {
        /* Copy only visible ROI pixels. Caller row padding and pixels outside
         * the ROI retain their prior contents, including for unaligned output. */
        const size_t pixel_bytes = rgb565_rows ? 2 : 1;
        const size_t offset = (size_t)r.x * pixel_bytes, bytes = (size_t)r.width * pixel_bytes;
        for (int y = r.y; y < r.y + r.height; ++y) {
            memcpy((uint8_t *)buffer->data + (size_t)y * buffer->stride_bytes + offset,
                   native->data + (size_t)y * view.stride_bytes + offset, bytes);
        }
        return;
    }
    for (int y = r.y; y < r.y + r.height; ++y) {
        for (int x = r.x; x < r.x + r.width; ++x) {
            evl_image_write_native(buffer, x, y, evl_image_read_native(&view, x, y));
        }
    }
}
rectangle_t evl_image_roi(const esp_vision_libs_image_view_t *view, const esp_vision_libs_rect_t *roi)
{
    return roi ? (rectangle_t) {
        roi->x, roi->y, roi->width, roi->height
}:
    (rectangle_t) {
        0, 0, view->width, view->height
    };
}
void evl_image_threshold_list(const esp_vision_libs_thresholds_t *t, list_t *list)
{
    list_init(list, sizeof(color_thresholds_list_lnk_data_t));
    for (size_t i = 0; i < t->count; ++i) {
        color_thresholds_list_lnk_data_t value = {.LMin = t->items[i].low[0], .LMax = t->items[i].high[0],
                                                  .AMin = t->items[i].low[1], .AMax = t->items[i].high[1], .BMin = t->items[i].low[2], .BMax = t->items[i].high[2]
                                                 };
        list_push_back(list, &value);
    }
}
int evl_image_color(esp_vision_libs_pixel_format_t format, esp_vision_libs_color_t color)
{
    // A neutral RGB8 color represents an exact grayscale scalar. Avoid
    // quantizing it through RGB565 before drawing or applying a scalar operand.
    if (color.r == color.g && color.g == color.b) {
        if (format == ESP_VISION_LIBS_GRAY8) {
            return color.r;
        }
        if (format == ESP_VISION_LIBS_GRAY1) {
            return color.r > 127;
        }
    }
    int p = COLOR_R8_G8_B8_TO_RGB565(color.r, color.g, color.b);
    return format == ESP_VISION_LIBS_GRAY1 ? COLOR_RGB565_TO_BINARY(p) : format == ESP_VISION_LIBS_GRAY8 ? COLOR_RGB565_TO_GRAYSCALE(p) : p;
}
