/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "preprocess_shared.hpp"
#include "dl_tool.hpp"
#include <new>
#include <cstring>

struct rgb565_bilinear_axis {
    size_t first, second;
    float first_weight, second_weight;
};

static rgb565_bilinear_axis rgb565_axis(int index, int length, float inverse, size_t step)
{
    const float coordinate = std::max(0.0f, std::min(static_cast<float>(length - 1), float(index) * inverse));
    const int first = static_cast<int>(coordinate);
    const int second = std::min(first + 1, length - 1);
    // Keep the original order of operations in both weights. 1 - (coordinate - first)
    // can round differently from (1 - coordinate) + first.
    return {size_t(first) * step, size_t(second) * step, 1 - coordinate + first, coordinate - first};
}

struct rgb565_channels {
    float red, green, blue;
};

static inline rgb565_channels rgb565_pixel(const uint8_t *p)
{
    const uint32_t pixel = p[0] | (uint32_t(p[1]) << 8);
    // The ESP-DL path discards the replicated low bits of expanded RGB565.
    return {float((pixel >> 8) & 0xf8), float((pixel >> 3) & 0xfc), float((pixel << 3) & 0xf8)};
}

static inline int8_t rgb565_interpolate_i8(float a, float b, float c, float d,
                                           const rgb565_bilinear_axis &x, const rgb565_bilinear_axis &y,
                                           float mean, float inverse_std, float quant_scale)
{
    const float pixel = (a * x.first_weight + b * x.second_weight) * y.first_weight +
                        (c * x.first_weight + d * x.second_weight) * y.second_weight;
    const float normalized = (pixel - mean) * inverse_std;
    const float scaled = normalized * quant_scale;
    return int8_t(dl::tool::round(std::max(-128.0f, std::min(127.0f, scaled))));
}

static bool preprocess_rgb565_nearest_i8(esp_vision_libs_model_t m, const esp_vision_libs_image_view_t *image,
                                         int width, int height, int channels, const esp_vision_libs_rect_t &area)
{
    auto &input = m->inputs[0];
    const auto &quantization = input.info.quantization;
    const auto &p = m->preprocess;
    if (m->info.backend != ESP_VISION_LIBS_ESPDL || image->format != ESP_VISION_LIBS_RGB565_LE ||
            p.interpolation != ESP_VISION_LIBS_NEAREST || channels != 3 ||
            input.info.dtype != ESP_VISION_LIBS_I8 || quantization.kind != ESP_VISION_LIBS_QUANT_POWER_OF_TWO ||
            quantization.count != 1) {
        return false;
    }
    const int exponent = quantization.exponents[0];
    if (exponent < -16 || exponent > 16) {
        return false;
    }

    // Nearest sampling reads one RGB565 pixel. Preserve the scalar path's
    // channel expansion, normalization, rounding, and full 8-bit pad colors.
    int8_t levels[3][64], padding[3] = {};
    const int red = p.rgb_swap ? 2 : 0, blue = p.rgb_swap ? 0 : 2;
    const uint8_t pad_rgb[] = {p.pad.r, p.pad.g, p.pad.b};
    for (int channel = 0; channel < 3; ++channel) {
        const int slot = p.rgb_swap ? 2 - channel : channel;
        const float inverse_std = 1.0f / p.std[slot];
        const auto quantize = [&](int sample_value, int8_t &quantized) {
            const float normalized = (float(sample_value) - p.mean[slot]) * inverse_std;
            const float scaled = std::ldexp(normalized, -exponent);
            if (!std::isfinite(scaled)) {
                return false;
            }
            quantized = int8_t(dl::tool::round(std::max(-128.0f, std::min(127.0f, scaled))));
            return true;
        };
        const int shift = channel == 1 ? 2 : 3;
        for (int i = 0; i < (256 >> shift); ++i) {
            if (!quantize(i << shift, levels[channel][i])) {
                return false;
            }
        }
        if (p.letterbox && !quantize(pad_rgb[channel], padding[slot])) {
            return false;
        }
    }

    if (size_t(area.width) > SIZE_MAX / sizeof(size_t)) {
        return false;
    }
    const size_t columns_bytes = size_t(area.width) * sizeof(size_t);
    const auto pool = evl_workspace_available(m->context, EVL_POOL_INTERNAL, alignof(size_t)) >= columns_bytes
                      ? EVL_POOL_INTERNAL : EVL_POOL_PSRAM;
    const auto mark = evl_workspace_mark(m->context);
    void *storage = nullptr;
    if (evl_workspace_alloc(m->context, pool, columns_bytes, alignof(size_t), &storage) != ESP_VISION_LIBS_OK) {
        return false;
    }
    auto *columns = new (storage) size_t[area.width];
    const float last_x = float(image->width - 1);
    for (int x = 0; x < area.width; ++x) {
        columns[x] = size_t(std::min(last_x, float(x) * m->inverse_x)) * 2;
    }

    const auto write_padding = [&padding](int8_t *out, int pixels) {
        for (int x = 0; x < pixels; ++x) {
            out[0] = padding[0];
            out[1] = padding[1];
            out[2] = padding[2];
            out += 3;
        }
        return out;
    };
    const auto *source = static_cast<const uint8_t *>(image->data);
    auto *destination = static_cast<int8_t *>(input.data);
    const float last_y = float(image->height - 1);
    const int right_pad = width - area.x - area.width;
    const size_t row_bytes = size_t(width) * 3;
    size_t previous_source_y = SIZE_MAX;
    for (int y = 0; y < height; ++y) {
        if (y < area.y || y >= area.y + area.height) {
            destination = write_padding(destination, width);
            continue;
        }
        const size_t sy = size_t(std::min(last_y, float(y - area.y) * m->inverse_y));
        // During upscaling, adjacent output rows can sample identical pixels.
        if (sy == previous_source_y) {
            std::memcpy(destination, destination - row_bytes, row_bytes);
            destination += row_bytes;
            continue;
        }
        previous_source_y = sy;
        const uint8_t *row = source + sy * image->stride_bytes;
        destination = write_padding(destination, area.x);
        for (int x = 0; x < area.width; ++x) {
            const uint8_t *pixel_bytes = row + columns[x];
            const uint32_t pixel = pixel_bytes[0] | (uint32_t(pixel_bytes[1]) << 8);
            destination[red] = levels[0][pixel >> 11];
            destination[1] = levels[1][(pixel >> 5) & 63];
            destination[blue] = levels[2][pixel & 31];
            destination += 3;
        }
        destination = write_padding(destination, right_pad);
    }
    evl_workspace_restore(m->context, mark);
    return true;
}

static bool preprocess_rgb565_bilinear_i8(esp_vision_libs_model_t m, const esp_vision_libs_image_view_t *image,
                                          int width, int height, int channels)
{
    auto &input = m->inputs[0];
    const auto &quantization = input.info.quantization;
    const auto &p = m->preprocess;
    if (m->info.backend != ESP_VISION_LIBS_ESPDL || image->format != ESP_VISION_LIBS_RGB565_LE ||
            p.interpolation != ESP_VISION_LIBS_BILINEAR || p.letterbox || channels != 3 ||
            input.info.dtype != ESP_VISION_LIBS_I8 || quantization.kind != ESP_VISION_LIBS_QUANT_POWER_OF_TWO ||
            quantization.count != 1 || size_t(width) > SIZE_MAX / sizeof(rgb565_bilinear_axis)) {
        return false;
    }
    const int exponent = quantization.exponents[0];
    if (exponent < -16 || exponent > 16) {
        return false;
    }
    float inverse_std[3];
    for (int c = 0; c < 3; ++c) {
        if (!(std::abs(p.mean[c]) <= 256.0f && p.std[c] >= (1.0f / 256.0f) && p.std[c] <= 256.0f)) {
            return false;
        }
        inverse_std[c] = 1.0f / p.std[c];
    }
    // With the admitted normalization and exponent bounds, scaling cannot
    // overflow. Products rounded in the subnormal range quantize to zero.
    const float quant_scale = std::ldexp(1.0f, -exponent);
    const size_t axis_bytes = size_t(width) * sizeof(rgb565_bilinear_axis);
    const size_t axis_alignment = alignof(rgb565_bilinear_axis);
    const auto pool = evl_workspace_available(m->context, EVL_POOL_INTERNAL, axis_alignment) >= axis_bytes
                      ? EVL_POOL_INTERNAL : EVL_POOL_PSRAM;
    const auto mark = evl_workspace_mark(m->context);
    void *storage = nullptr;
    if (evl_workspace_alloc(m->context, pool, axis_bytes, axis_alignment, &storage) != ESP_VISION_LIBS_OK) {
        return false;
    }
    auto *columns = new (storage) rgb565_bilinear_axis[width];
    for (int x = 0; x < width; ++x) {
        columns[x] = rgb565_axis(x, image->width, m->inverse_x, 2);
    }
    const int red = p.rgb_swap ? 2 : 0, blue = p.rgb_swap ? 0 : 2;
    const rgb565_channels means{p.mean[red], p.mean[1], p.mean[blue]};
    const rgb565_channels gains{inverse_std[red], inverse_std[1], inverse_std[blue]};
    const auto *source = static_cast<const uint8_t *>(image->data);
    auto *destination = static_cast<int8_t *>(input.data);
    for (int y = 0; y < height; ++y) {
        const auto row = rgb565_axis(y, image->height, m->inverse_y, image->stride_bytes);
        const uint8_t *top = source + row.first;
        const uint8_t *bottom = source + row.second;
        for (int x = 0; x < width; ++x) {
            const auto &column = columns[x];
            const auto a = rgb565_pixel(top + column.first);
            const auto b = rgb565_pixel(top + column.second);
            const auto c = rgb565_pixel(bottom + column.first);
            const auto d = rgb565_pixel(bottom + column.second);
            destination[red] = rgb565_interpolate_i8(a.red, b.red, c.red, d.red, column, row,
                                                     means.red, gains.red, quant_scale);
            destination[1] = rgb565_interpolate_i8(a.green, b.green, c.green, d.green, column, row,
                                                   means.green, gains.green, quant_scale);
            destination[blue] = rgb565_interpolate_i8(a.blue, b.blue, c.blue, d.blue, column, row,
                                                      means.blue, gains.blue, quant_scale);
            destination += 3;
        }
    }
    evl_workspace_restore(m->context, mark);
    return true;
}

struct evl_espdl_preprocess_ops {
    static bool fast(esp_vision_libs_model_t m, const esp_vision_libs_image_view_t *image,
                     int width, int height, int channels, const esp_vision_libs_rect_t &area)
    {
        return preprocess_rgb565_nearest_i8(m, image, width, height, channels, area) ||
               preprocess_rgb565_bilinear_i8(m, image, width, height, channels);
    }
    static int round(float value)
    {
        return dl::tool::round(value);
    }
};

esp_vision_libs_status_t evl_espdl_preprocess(esp_vision_libs_model_t model, const esp_vision_libs_image_view_t *image)
{
    return evl_preprocess_image<evl_espdl_preprocess_ops>(model, image);
}
