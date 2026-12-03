/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"
#include "imlib.h"
#include <string.h>

void evl_image_backend_rgb565_lab(uint16_t pixel, int lab[3])
{
    lab[0] = COLOR_RGB565_TO_L(pixel);
    lab[1] = COLOR_RGB565_TO_A(pixel);
    lab[2] = COLOR_RGB565_TO_B(pixel);
}

void evl_image_backend_read_rgb(const esp_vision_libs_image_view_t *v, uint32_t x, uint32_t y, float rgb[3])
{
    uint32_t p = evl_image_read_native(v, x, y);
    if (v->format == ESP_VISION_LIBS_RGB888) {
        rgb[0] = p >> 16;
        rgb[1] = (p >> 8) & 255;
        rgb[2] = p & 255;
    } else if (v->format == ESP_VISION_LIBS_RGB565_LE) {
        rgb[0] = COLOR_RGB565_TO_R8(p);
        rgb[1] = COLOR_RGB565_TO_G8(p);
        rgb[2] = COLOR_RGB565_TO_B8(p);
    } else if (v->format >= ESP_VISION_LIBS_YUYV422) {
        const uint8_t *row = (const uint8_t *)v->data + y * v->stride_bytes;
        unsigned pair = x & ~1U;
        int a = 128, b = 128;
        if (pair + 1 < v->width) {
            a = row[pair * 2 + 1];
            b = row[pair * 2 + 3];
        } else if (v->width >= 2) {
            a = row[x * 2 + 1];
            b = row[(x - 1) * 2 + 1];
        }
        int u = (v->format == ESP_VISION_LIBS_YUYV422 ? a : b) - 128;
        int vv = (v->format == ESP_VISION_LIBS_YUYV422 ? b : a) - 128;
        int yy = row[x * 2];
        /* Preserve the canonical imlib YUV conversion's channel convention. */
        int r = IM_CLAMP(yy + ((179 * u) >> 7), 0, 255);
        int g = IM_CLAMP(yy - (((44 * vv) + (91 * u)) >> 7), 0, 255);
        int b8 = IM_CLAMP(yy + ((227 * vv) >> 7), 0, 255);
        uint16_t q = COLOR_R8_G8_B8_TO_RGB565(r, g, b8);
        rgb[0] = COLOR_RGB565_TO_R8(q);
        rgb[1] = COLOR_RGB565_TO_G8(q);
        rgb[2] = COLOR_RGB565_TO_B8(q);
    } else {
        rgb[0] = rgb[1] = rgb[2] = v->format == ESP_VISION_LIBS_GRAY1 ? p * 255 : p;
    }
}

void evl_image_backend_color_convert(const esp_vision_libs_color_value_t *source,
                                     esp_vision_libs_color_space_t space, esp_vision_libs_color_value_t *out)
{
    uint16_t pixel;
    switch (source->space) {
    case ESP_VISION_LIBS_COLOR_BINARY:
        pixel = COLOR_BINARY_TO_RGB565(source->channels[0]);
        break;
    case ESP_VISION_LIBS_COLOR_GRAY:
        pixel = COLOR_GRAYSCALE_TO_RGB565(source->channels[0]);
        break;
    case ESP_VISION_LIBS_COLOR_RGB:
        pixel = COLOR_R8_G8_B8_TO_RGB565(source->channels[0], source->channels[1], source->channels[2]);
        break;
    case ESP_VISION_LIBS_COLOR_LAB:
        pixel = imlib_lab_to_rgb(source->channels[0], source->channels[1], source->channels[2]);
        break;
    default:
        pixel = imlib_yuv_to_rgb(source->channels[0], source->channels[1], source->channels[2]);
        break;
    }
    memset(out, 0, sizeof(*out));
    out->space = space;
    switch (space) {
    case ESP_VISION_LIBS_COLOR_BINARY:
        out->channels[0] = COLOR_RGB565_TO_BINARY(pixel);
        break;
    case ESP_VISION_LIBS_COLOR_GRAY:
        out->channels[0] = COLOR_RGB565_TO_GRAYSCALE(pixel);
        break;
    case ESP_VISION_LIBS_COLOR_RGB:
        out->channels[0] = COLOR_RGB565_TO_R8(pixel);
        out->channels[1] = COLOR_RGB565_TO_G8(pixel);
        out->channels[2] = COLOR_RGB565_TO_B8(pixel);
        break;
    case ESP_VISION_LIBS_COLOR_LAB:
        out->channels[0] = COLOR_RGB565_TO_L(pixel);
        out->channels[1] = COLOR_RGB565_TO_A(pixel);
        out->channels[2] = COLOR_RGB565_TO_B(pixel);
        break;
    default:
        out->channels[0] = COLOR_RGB565_TO_Y(pixel);
        out->channels[1] = COLOR_RGB565_TO_U(pixel);
        out->channels[2] = COLOR_RGB565_TO_V(pixel);
        break;
    }
}
