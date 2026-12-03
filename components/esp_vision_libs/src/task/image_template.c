/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_features_backend.h"
#include "validation_image.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <string.h>

#if defined(ESP_VISION_LIBS_RISCV_PIE_TEMPLATE)
#include "image_backend.h"

uint32_t evl_pie_template_dot_u8(const uint8_t *row, const uint8_t *needle,
                                 size_t row_stride, size_t needle_stride, uint32_t vectors,
                                 uint32_t height, uint32_t source_offset);
#endif

typedef struct {
    uint32_t sum;
    uint32_t square;
} template_moments_t;

static bool template_arguments(const esp_vision_libs_image_view_t *image,
                               const esp_vision_libs_image_view_t *pattern,
                               const esp_vision_libs_rect_t *roi,
                               const esp_vision_libs_template_config_t *config)
{
    return evl_api_image(image) && evl_api_image(pattern) &&
           evl_api_roi(roi, image->width, image->height) &&
           evl_api_array(config, 1, sizeof(*config)) &&
           evl_api_enum(config->method, ESP_VISION_LIBS_SEARCH_DS) &&
           isfinite(config->threshold) && config->threshold >= -1 && config->threshold <= 1 &&
           config->step >= 1 && config->step <= INT_MAX &&
           pattern->width <= (roi ? (uint32_t)roi->width : image->width) &&
           pattern->height <= (roi ? (uint32_t)roi->height : image->height);
}

static bool template_gray(const esp_vision_libs_image_view_t *image,
                          const esp_vision_libs_image_view_t *pattern)
{
    return image->format == ESP_VISION_LIBS_GRAY8 && pattern->format == ESP_VISION_LIBS_GRAY8;
}

static bool template_ex_direct(const esp_vision_libs_image_view_t *pattern,
                               const esp_vision_libs_template_config_t *config)
{
    return config->method == ESP_VISION_LIBS_SEARCH_EX &&
           pattern->width * pattern->height <= INT32_MAX / (255U * 255U);
}

static bool template_ds_direct(const esp_vision_libs_image_view_t *pattern,
                               const esp_vision_libs_template_config_t *config)
{
    return config->method == ESP_VISION_LIBS_SEARCH_DS &&
           pattern->width * pattern->height <= INT32_MAX / (255U * 255U);
}

static bool template_output_valid(const esp_vision_libs_image_view_t *image,
                                  const esp_vision_libs_image_view_t *pattern,
                                  const esp_vision_libs_rect_t *roi,
                                  const esp_vision_libs_template_config_t *config,
                                  const void *out, size_t size)
{
    return !evl_api_overlap(out, size, image, sizeof(*image)) &&
           !evl_api_overlap(out, size, image->data, image->size_bytes) &&
           !evl_api_overlap(out, size, pattern, sizeof(*pattern)) &&
           !evl_api_overlap(out, size, pattern->data, pattern->size_bytes) &&
           !evl_api_overlap(out, size, roi, roi ? sizeof(*roi) : 0) &&
           !evl_api_overlap(out, size, config, sizeof(*config));
}

esp_vision_libs_status_t esp_vision_libs_match_template_workspace(
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_image_view_t *pattern,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_template_config_t *config,
    size_t *bytes)
{
    if (!template_arguments(image, pattern, roi, config) ||
            !evl_api_array(bytes, 1, sizeof(*bytes)) ||
            !template_output_valid(image, pattern, roi, config, bytes, sizeof(*bytes))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!template_gray(image, pattern)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (template_ds_direct(pattern, config)) {
        *bytes = 0;
        return ESP_VISION_LIBS_OK;
    }
    if (!template_ex_direct(pattern, config)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const size_t width = roi ? (uint32_t)roi->width : image->width;
    *bytes = width * sizeof(template_moments_t) + _Alignof(template_moments_t) - 1;
    return ESP_VISION_LIBS_OK;
}

static template_moments_t template_pattern_moments(const esp_vision_libs_image_view_t *pattern)
{
    template_moments_t result = {0};
    const uint8_t *pixels = pattern->data;
    for (uint32_t y = 0; y < pattern->height; ++y) {
        const uint8_t *row = pixels + (size_t)y * pattern->stride_bytes;
        for (uint32_t x = 0; x < pattern->width; ++x) {
            unsigned value = row[x];
            result.sum += value;
            result.square += value * value;
        }
    }
    return result;
}

static template_moments_t template_window(const template_moments_t *columns, uint32_t width)
{
    template_moments_t result = {0};
    for (uint32_t x = 0; x < width; ++x) {
        result.sum += columns[x].sum;
        result.square += columns[x].square;
    }
    return result;
}

static void template_update_columns(template_moments_t *columns, uint32_t width, const uint8_t *pixels,
                                    size_t stride, uint32_t y, uint32_t height, uint32_t step)
{
    if (!y || step >= height) {
        memset(columns, 0, width * sizeof(*columns));
        for (uint32_t i = 0; i < height; ++i) {
            const uint8_t *row = pixels + (size_t)(y + i) * stride;
            for (uint32_t x = 0; x < width; ++x) {
                const unsigned value = row[x];
                columns[x].sum += value;
                columns[x].square += value * value;
            }
        }
        return;
    }
    for (uint32_t i = 0; i < step; ++i) {
        const uint8_t *leaving = pixels + (size_t)(y - step + i) * stride;
        const uint8_t *entering = leaving + (size_t)height * stride;
        for (uint32_t x = 0; x < width; ++x) {
            const unsigned a = leaving[x], b = entering[x];
            columns[x].sum = columns[x].sum - a + b;
            columns[x].square = columns[x].square - a * a + b * b;
        }
    }
}

static uint32_t template_dot(const uint8_t *pixels, size_t stride,
                             const esp_vision_libs_image_view_t *pattern)
{
    uint32_t sum0 = 0, sum1 = 0, sum2 = 0, sum3 = 0;
    const uint8_t *pattern_pixels = pattern->data;
    for (uint32_t y = 0; y < pattern->height; ++y) {
        const uint8_t *row = pixels + (size_t)y * stride;
        const uint8_t *needle = pattern_pixels + (size_t)y * pattern->stride_bytes;
        uint32_t x = 0;
        for (; x + 4 <= pattern->width; x += 4) {
            sum0 += (unsigned)row[x] * needle[x];
            sum1 += (unsigned)row[x + 1] * needle[x + 1];
            sum2 += (unsigned)row[x + 2] * needle[x + 2];
            sum3 += (unsigned)row[x + 3] * needle[x + 3];
        }
        for (; x < pattern->width; ++x) {
            sum0 += (unsigned)row[x] * needle[x];
        }
    }
    return (sum0 + sum1) + (sum2 + sum3);
}

static uint32_t template_centered_square(template_moments_t moments, uint32_t mean, uint32_t count)
{
    return moments.square - mean * moments.sum - mean * (moments.sum - mean * count);
}

static float template_ds_score(const esp_vision_libs_image_view_t *image,
                               const esp_vision_libs_image_view_t *pattern,
                               uint32_t x, uint32_t y, int32_t pattern_mean,
                               uint32_t full_pattern_sum, float pattern_norm)
{
    const uint32_t remaining_x = image->width - x, remaining_y = image->height - y;
    const uint32_t width = pattern->width < remaining_x ? pattern->width : remaining_x;
    const uint32_t height = pattern->height < remaining_y ? pattern->height : remaining_y;
    template_moments_t window = {0};
    uint32_t dot = 0;
    const bool clipped = width != pattern->width || height != pattern->height;
    uint32_t pattern_sum = clipped ? 0 : full_pattern_sum;
    const uint8_t *input = (const uint8_t *)image->data + y * image->stride_bytes + x;
    const uint8_t *needle = pattern->data;

    // One scan evaluates a clipped candidate without an integral image of the scene.
    for (uint32_t v = 0; v < height; ++v) {
        const uint8_t *row = input + v * image->stride_bytes;
        const uint8_t *target = needle + v * pattern->stride_bytes;
        if (clipped) {
            for (uint32_t u = 0; u < width; ++u) {
                const unsigned a = row[u], b = target[u];
                window.sum += a;
                window.square += a * a;
                pattern_sum += b;
                dot += a * b;
            }
        } else {
            for (uint32_t u = 0; u < width; ++u) {
                const unsigned a = row[u];
                window.sum += a;
                window.square += a * a;
                dot += a * target[u];
            }
        }
    }
    const uint32_t count = width * height;
    const uint32_t mean = window.sum / count;
    const uint32_t window_square = template_centered_square(window, mean, count);
    if (!window_square) {
        return -FLT_MAX;
    }
    // Expand sum((a-mean)*(b-pattern_mean)) with the same truncated means.
    const int32_t remainder = (int32_t)pattern_sum - pattern_mean * (int32_t)count;
    const int32_t numerator = (int32_t)dot - pattern_mean * (int32_t)window.sum - (int32_t)mean * remainder;
    return numerator / (sqrtf((float)window_square) * pattern_norm);
}

static esp_vision_libs_template_result_t template_ds(const esp_vision_libs_image_view_t *image,
                                                     const esp_vision_libs_image_view_t *pattern,
                                                     float threshold)
{
    const uint32_t count = pattern->width * pattern->height;
    const template_moments_t needle = template_pattern_moments(pattern);
    const uint32_t mean = needle.sum / count;
    const uint32_t square = template_centered_square(needle, mean, count);
    esp_vision_libs_template_result_t result = {.correlation = -FLT_MAX};
    if (!square) {
        return result;
    }
    const float pattern_norm = sqrtf((float)square);
    static const int8_t offsets[][2] = {
        {0, 0}, {2, 0}, {1, 1}, {0, 2}, {-1, 1}, {-2, 0}, {-1, -1}, {0, -2}, {1, -1}
    };
    const int width = (int)image->width, height = (int)image->height;
    const int pattern_width = (int)pattern->width, pattern_height = (int)pattern->height;
    int x = width / 2 - pattern_width / 2, y = height / 2 - pattern_height / 2;
    int best_x = 0, best_y = 0;
    int step = pattern_width;
    float diagonal_scores[4];
    unsigned cached_diagonals = 0;
    int cached_x = x, cached_y = y, cached_half_step = step / 2;
    uint64_t last_yield = evl_port_now_us();
    while (step > 0) {
        const int half_step = step / 2;
        /* Consecutive descending steps can visit exactly the same diagonals.
         * Compare their previous scores in the original candidate order. */
        if (x != cached_x || y != cached_y || half_step != cached_half_step) {
            cached_diagonals = 0;
            cached_x = x;
            cached_y = y;
            cached_half_step = half_step;
        }
        for (size_t i = 0; i < sizeof(offsets) / sizeof(*offsets); ++i) {
            // Legacy candidates are narrowed to signed 16-bit coordinates.
            const int16_t sx = x + offsets[i][0] * step / 2, sy = y + offsets[i][1] * step / 2;
            if (sx >= width || sy >= height ||
                    (result.correlation > -FLT_MAX && sx == best_x && sy == best_y)) {
                continue;
            }
            // Nonzero even indices are the diagonal entries in offsets.
            const unsigned diagonal = i && !(i & 1U) ? 1U << (i / 2) : 0;
            float score;
            if (cached_diagonals & diagonal) {
                score = diagonal_scores[i / 2 - 1];
            } else {
                score = template_ds_score(image, pattern, sx < 0 ? 0 : sx, sy < 0 ? 0 : sy,
                                          (int32_t)mean, needle.sum, pattern_norm);
                if (diagonal) {
                    diagonal_scores[i / 2 - 1] = score;
                    cached_diagonals |= diagonal;
                }
            }
            if (score > result.correlation) {
                result.correlation = score;
                best_x = sx;
                best_y = sy;
            }
        }
        if (x == best_x && y == best_y) {
            --step;
        }
        x = best_x;
        y = best_y;
        if (evl_port_now_us() - last_yield >= UINT64_C(10000)) {
            evl_port_yield();
            last_yield = evl_port_now_us();
        }
    }
    result.valid = result.correlation > threshold;
    if (result.valid) {
        result.box = (esp_vision_libs_rect_t) {
            x < 0 ? 0 : x, y < 0 ? 0 : y,
            x + pattern_width > width ? width - x : pattern_width,
            y + pattern_height > height ? height - y : pattern_height
        };
    }
    return result;
}

static void template_ex(const esp_vision_libs_image_view_t *image,
                        const esp_vision_libs_image_view_t *pattern,
                        const esp_vision_libs_rect_t *roi,
                        const esp_vision_libs_template_config_t *config,
                        template_moments_t *columns,
                        esp_vision_libs_template_result_t *out)
{
    const uint32_t x0 = roi ? (uint32_t)roi->x : 0, y0 = roi ? (uint32_t)roi->y : 0;
    const uint32_t width = roi ? (uint32_t)roi->width : image->width;
    const uint32_t height = roi ? (uint32_t)roi->height : image->height;
    const uint32_t count = pattern->width * pattern->height;
    const uint32_t step = config->step;
    const uint8_t *pixels = (const uint8_t *)image->data + (size_t)y0 * image->stride_bytes + x0;
    const template_moments_t needle = template_pattern_moments(pattern);
    const uint32_t mean = needle.sum / count;
    const uint32_t mean_remainder = needle.sum - count * mean;
    const uint32_t variance = needle.square - mean * needle.sum - mean * mean_remainder;
    const float needle_norm = sqrtf((float)variance);
    esp_vision_libs_template_result_t result = {0};
    uint64_t last_yield = evl_port_now_us();
#if defined(ESP_VISION_LIBS_RISCV_PIE_TEMPLATE)
    const bool pie = !(((uintptr_t)image->data | (uintptr_t)pattern->data | image->stride_bytes |
                        pattern->stride_bytes | pattern->width) & 15U) && evl_pie_task_allowed();
#endif

    for (uint32_t y = 0; variance && y <= height - pattern->height; y += step) {
        template_update_columns(columns, width, pixels, image->stride_bytes, y, pattern->height, step);
        template_moments_t window = template_window(columns, pattern->width);
        const uint8_t *row = pixels + (size_t)y * image->stride_bytes;
        const uint32_t last_x = width - pattern->width;
        for (uint32_t x = 0; x <= last_x; x += step) {
            // Preserve the legacy float variance and truncated means used in scoring.
            const float window_average = window.sum / (float)count;
            const float variance_float = window.square - window.sum * window_average;
            const uint32_t window_variance = variance_float > 0 ? (uint32_t)variance_float : 0;
            if (window_variance) {
                const uint32_t window_mean = (uint32_t)window_average;
                uint32_t dot;
#if defined(ESP_VISION_LIBS_RISCV_PIE_TEMPLATE)
                const uint32_t start = x0 + x;
                const uint32_t offset = start & 15U;
                const uint32_t available = image->width - start - pattern->width;
                // A spliced load uses two aligned vectors. Keep both within
                // each valid source row, including an unpadded final row.
                if (pie && (!offset || available >= 16U - offset)) {
                    dot = evl_pie_template_dot_u8(row + x - offset, pattern->data,
                                                  image->stride_bytes, pattern->stride_bytes,
                                                  pattern->width / 16, pattern->height, offset);
                } else
#endif
                {
                    dot = template_dot(row + x, image->stride_bytes, pattern);
                }
                // The template size bound makes each product and both
                // subtractions fit in int32_t for the centered dot product.
                const int32_t numerator = (int32_t)dot - (int32_t)(mean * window.sum) -
                                          (int32_t)(window_mean * mean_remainder);
                const float score = numerator / (sqrtf((float)window_variance) * needle_norm);
                if (score > result.correlation) {
                    result.correlation = score;
                    result.box = (esp_vision_libs_rect_t) {
                        x0 + x, y0 + y, pattern->width, pattern->height
                    };
                }
            }
            if (step <= last_x - x) {
                if (step >= pattern->width) {
                    window = template_window(columns + x + step, pattern->width);
                } else {
                    for (uint32_t i = 0; i < step; ++i) {
                        const template_moments_t a = columns[x + i], b = columns[x + pattern->width + i];
                        window.sum = window.sum - a.sum + b.sum;
                        window.square = window.square - a.square + b.square;
                    }
                }
            }
        }
        const uint64_t now = evl_port_now_us();
        if (now - last_yield >= UINT64_C(10000)) {
            evl_port_yield();
            last_yield = evl_port_now_us();
        }
    }
    result.valid = result.correlation > config->threshold;
    if (!result.valid) {
        result.box = (esp_vision_libs_rect_t) {
            0
        };
    }
    *out = result;
}

esp_vision_libs_status_t esp_vision_libs_match_template(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_image_view_t *pattern,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_template_config_t *config,
    esp_vision_libs_template_result_t *out)
{
    if (!context || !template_arguments(image, pattern, roi, config) ||
            !evl_api_array(out, 1, sizeof(*out)) ||
            !template_output_valid(image, pattern, roi, config, out, sizeof(*out))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!template_gray(image, pattern)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const bool ds = template_ds_direct(pattern, config);
    if (!ds && !template_ex_direct(pattern, config)) {
        return evl_imlib_feature_run(context, FEATURE_TEMPLATE, image, roi, config, sizeof(*config), out, pattern, NULL);
    }
    esp_vision_libs_status_t status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    const bool inputs_overlap = evl_context_overlaps(context, image->data, image->size_bytes) ||
                                evl_context_overlaps(context, pattern->data, pattern->size_bytes);
    if (evl_context_overlaps(context, out, sizeof(*out))) {
        status = ESP_VISION_LIBS_INVALID_ARGUMENT;
    } else if (inputs_overlap) {
        if (ds) {
            evl_context_leave(context);
            return evl_imlib_feature_run(context, FEATURE_TEMPLATE, image, roi, config, sizeof(*config), out, pattern, NULL);
        }
        status = ESP_VISION_LIBS_INVALID_ARGUMENT;
    } else if (ds) {
        // Preserve the legacy full-scene diamond search and its internal step sequence.
        *out = template_ds(image, pattern, config->threshold);
    } else {
        const size_t width = roi ? (uint32_t)roi->width : image->width;
        const size_t bytes = width * sizeof(template_moments_t);
        const size_t alignment = _Alignof(template_moments_t);
        const evl_workspace_mark_t mark = evl_workspace_mark(context);
        const evl_pool_t pool = evl_workspace_available(context, EVL_POOL_INTERNAL, alignment) >= bytes ?
                                EVL_POOL_INTERNAL : EVL_POOL_PSRAM;
        void *columns;
        status = evl_workspace_alloc(context, pool, bytes, alignment, &columns);
        if (status == ESP_VISION_LIBS_OK) {
            esp_vision_libs_template_result_t result;
            template_ex(image, pattern, roi, config, columns, &result);
            status = evl_workspace_restore(context, mark);
            if (status == ESP_VISION_LIBS_OK) {
                *out = result;
            }
        }
    }
    evl_context_leave(context);
    return status;
}
