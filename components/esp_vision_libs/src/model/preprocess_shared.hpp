/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once
#include "model_internal.hpp"
extern "C" {
#include "evl_image.h"
}
#include <algorithm>
#include <cmath>

static void sample(const esp_vision_libs_image_view_t *image, float x, float y, bool bilinear, bool espdl, float rgb[3])
{
    x = std::max(0.0f, std::min(static_cast<float>(image->width - 1), x));
    y = std::max(0.0f, std::min(static_cast<float>(image->height - 1), y));
    const int x0 = static_cast<int>(x), y0 = static_cast<int>(y);
    evl_image_read_rgb(image, x0, y0, rgb);
    if (espdl && image->format == ESP_VISION_LIBS_RGB565_LE) {
        rgb[0] = int(rgb[0]) & ~7;
        rgb[1] = int(rgb[1]) & ~3;
        rgb[2] = int(rgb[2]) & ~7;
    }
    if (!bilinear) {
        return;
    }
    float right[3], below[3], diagonal[3];
    const int x1 = std::min<int>(x0 + 1, image->width - 1), y1 = std::min<int>(y0 + 1, image->height - 1);
    evl_image_read_rgb(image, x1, y0, right);
    evl_image_read_rgb(image, x0, y1, below);
    evl_image_read_rgb(image, x1, y1, diagonal);
    if (espdl && image->format == ESP_VISION_LIBS_RGB565_LE) {
        for (auto *pixel : {
                    right, below, diagonal
                }) {
            pixel[0] = int(pixel[0]) & ~7;
            pixel[1] = int(pixel[1]) & ~3;
            pixel[2] = int(pixel[2]) & ~7;
        }
    }
    for (int c = 0; c < 3; ++c) {
        rgb[c] = (rgb[c] * (1 - x + x0) + right[c] * (x - x0)) * (1 - y + y0) +
                 (below[c] * (1 - x + x0) + diagonal[c] * (x - x0)) * (y - y0);
    }
}

template <typename Ops>
static esp_vision_libs_status_t evl_preprocess_image(esp_vision_libs_model_t m, const esp_vision_libs_image_view_t *image)
{
    auto &input = m->inputs[0];
    const auto &info = input.info;
    const auto &p = m->preprocess;
    if (info.quantization.count > 1 || (info.dtype != ESP_VISION_LIBS_F32 && info.dtype != ESP_VISION_LIBS_I8 && info.dtype != ESP_VISION_LIBS_U8 && info.dtype != ESP_VISION_LIBS_I16)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const int height = info.dimensions[1], width = info.dimensions[2], channels = info.dimensions[3];
    int resized_w = width, resized_h = height, offset_x = 0, offset_y = 0;
    if (p.letterbox) {
        const float scale = std::min(float(width) / image->width, float(height) / image->height);
        if (float(width) / image->width < float(height) / image->height) {
            resized_h = std::max(1, int(image->height * scale));
        } else {
            resized_w = std::max(1, int(image->width * scale));
        }
        offset_x = (width - resized_w) / 2;
        offset_y = (height - resized_h) / 2;
    }
    m->inverse_x = float(image->width) / resized_w;
    m->inverse_y = float(image->height) / resized_h;
    m->border_left = offset_x;
    m->border_top = offset_y;
    m->resized_width = resized_w;
    m->resized_height = resized_h;
    const esp_vision_libs_rect_t area {offset_x, offset_y, resized_w, resized_h};
    if (Ops::fast(m, image, width, height, channels, area)) {
        return ESP_VISION_LIBS_OK;
    }
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            float rgb[3] = {float(p.pad.r), float(p.pad.g), float(p.pad.b)};
            if (x >= offset_x && x < offset_x + resized_w && y >= offset_y && y < offset_y + resized_h) {
                const float sx = float(x - offset_x) * m->inverse_x;
                const float sy = float(y - offset_y) * m->inverse_y;
                sample(image, sx, sy, p.interpolation == ESP_VISION_LIBS_BILINEAR, m->info.backend == ESP_VISION_LIBS_ESPDL, rgb);
            }
            if (p.rgb_swap) {
                std::swap(rgb[0], rgb[2]);
            }
            if (channels == 1) {
                if (m->info.backend == ESP_VISION_LIBS_ESPDL) {
                    rgb[0] = (int(rgb[0]) * 9798 + int(rgb[1]) * 19235 + int(rgb[2]) * 3735 + 16384) >> 15;
                } else {
                    rgb[0] = (rgb[0] * 77 + rgb[1] * 150 + rgb[2] * 29) / 256;
                }
            }
            for (int c = 0; c < channels; ++c) {
                const size_t i = (size_t(y) * width + x) * channels + c;
                float value = m->info.backend == ESP_VISION_LIBS_ESPDL ? (rgb[c] - p.mean[c]) * (1.f / p.std[c]) : (rgb[c] - p.mean[c]) / p.std[c];
                if (!std::isfinite(value)) {
                    return ESP_VISION_LIBS_INVALID_ARGUMENT;
                }
                if (info.dtype == ESP_VISION_LIBS_F32) {
                    static_cast<float *>(input.data)[i] = value;
                } else {
                    if (info.quantization.kind == ESP_VISION_LIBS_QUANT_AFFINE) {
                        value = value / info.quantization.scales[0] + info.quantization.zero_points[0];
                    } else if (info.quantization.kind == ESP_VISION_LIBS_QUANT_POWER_OF_TWO) {
                        value = std::ldexp(value, -info.quantization.exponents[0]);
                    }
                    if (!std::isfinite(value)) {
                        return ESP_VISION_LIBS_INVALID_ARGUMENT;
                    }
                    const float lower = info.dtype == ESP_VISION_LIBS_I8 ? -128.f : info.dtype == ESP_VISION_LIBS_I16 ? -32768.f : 0.f;
                    const float upper = info.dtype == ESP_VISION_LIBS_I8 ? 127.f : info.dtype == ESP_VISION_LIBS_I16 ? 32767.f : 255.f;
                    value = std::max(lower, std::min(upper, value));
                    const int rounded = Ops::round(value);
                    if (info.dtype == ESP_VISION_LIBS_I8) {
                        static_cast<int8_t *>(input.data)[i] = int8_t(rounded);
                    } else if (info.dtype == ESP_VISION_LIBS_I16) {
                        static_cast<int16_t *>(input.data)[i] = int16_t(rounded);
                    } else {
                        static_cast<uint8_t *>(input.data)[i] = uint8_t(rounded);
                    }
                }
            }
        }
    }
    return ESP_VISION_LIBS_OK;
}
