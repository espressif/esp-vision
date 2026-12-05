/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "py_image_view.h"
#include "esp_vision_image_compat.h"

/* Map the OpenMV pixel format and packed rows to a synchronous Libs view.
 * The view borrows the existing pixels without allocation or copying. The
 * firmware owner keeps the GC-backed or platform buffer alive until return.
 */
bool py_image_borrow_pixels(const image_t *image, esp_vision_libs_image_view_t *out)
{
    if (!image || !out || image->w <= 0 || image->h <= 0) {
        return false;
    }
    esp_vision_libs_pixel_format_t format;
    switch (image->pixfmt) {
    case PIXFORMAT_BINARY: format = ESP_VISION_LIBS_GRAY1; break;
    case PIXFORMAT_GRAYSCALE: format = ESP_VISION_LIBS_GRAY8; break;
    case PIXFORMAT_RGB565: format = ESP_VISION_LIBS_RGB565_LE; break;
    case PIXFORMAT_BAYER_BGGR: format = ESP_VISION_LIBS_BAYER_BGGR8; break;
    case PIXFORMAT_BAYER_GBRG: format = ESP_VISION_LIBS_BAYER_GBRG8; break;
    case PIXFORMAT_BAYER_GRBG: format = ESP_VISION_LIBS_BAYER_GRBG8; break;
    case PIXFORMAT_BAYER_RGGB: format = ESP_VISION_LIBS_BAYER_RGGB8; break;
    case PIXFORMAT_YUV422: format = ESP_VISION_LIBS_YUYV422; break;
    case PIXFORMAT_YVU422: format = ESP_VISION_LIBS_YVYU422; break;
    default: return false;
    }
    size_t stride = (size_t)image->w;
    if (format == ESP_VISION_LIBS_GRAY1) {
        stride = ((stride + 31U) / 32U) * sizeof(uint32_t);
    } else if (format == ESP_VISION_LIBS_RGB565_LE || format == ESP_VISION_LIBS_YUYV422 || format == ESP_VISION_LIBS_YVYU422) {
        stride *= 2;
    }
    if (stride > SIZE_MAX / (size_t)image->h) {
        return false;
    }
    *out = (esp_vision_libs_image_view_t) {
        .data = image->data,
        .size_bytes = stride * (size_t)image->h,
        .width = (uint32_t)image->w,
        .height = (uint32_t)image->h,
        .stride_bytes = stride,
        .format = format,
    };
    return true;
}

bool py_image_borrow_source(const image_t *image, esp_vision_image_source_t *out)
{
    if (!image || !out || image->w <= 0 || image->h <= 0) {
        return false;
    }
    if (image->is_compressed) {
        *out = (esp_vision_image_source_t) {
            .compressed = true,
            .encoded = {
                .bytes = {.data = image->data, .size_bytes = image->size},
                .width = (uint32_t)image->w,
                .height = (uint32_t)image->h,
                .codec = image->pixfmt == PIXFORMAT_PNG ? ESP_VISION_LIBS_CODEC_PNG : ESP_VISION_LIBS_CODEC_JPEG,
            },
        };
        return true;
    }
    if (!py_image_borrow_pixels(image, &out->raw)) {
        return false;
    }
    out->compressed = false;
    return true;
}
