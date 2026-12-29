/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"
#include "validation_image.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { GAUSSIAN_ROW_ALIGNMENT = 16, GRAY5_ROWS = 3 };

static bool gaussian_q16(const esp_vision_libs_image_view_t *source,
                         const esp_vision_libs_gaussian_config_t *config,
                         int32_t *multiplier, int32_t *add)
{
    const unsigned radius = config->common.radius;
    if (source->format != ESP_VISION_LIBS_GRAY8 ||
            (radius != 2 && (radius != 1 || config->common.mask))) {
        return false;
    }
    const int kernel_sum = radius == 2 ? 256 : 16;
    const int center_weight = radius == 2 ? 36 : 4;
    const float scale = roundf(65536.0f * (config->multiplier / (config->unsharp ? -kernel_sum : kernel_sum)));
    const float bias = roundf(65536.0f * config->add);
    const unsigned bound = (config->unsharp ? 3 * kernel_sum - 2 * center_weight : kernel_sum) * 255;
    if (fabs((double)scale) * bound + fabs((double)bias) > INT32_MAX) {
        return false;
    }
    *multiplier = (int32_t)scale;
    *add = (int32_t)bias;
    return true;
}

static bool gaussian_config_valid(const esp_vision_libs_gaussian_config_t *config,
                                  const esp_vision_libs_image_view_t *source)
{
    return evl_api_array(config, 1, sizeof(*config)) && evl_api_filter(&config->common, source) &&
           isfinite(config->multiplier) && isfinite(config->add);
}

esp_vision_libs_status_t esp_vision_libs_image_gaussian_workspace(
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_gaussian_config_t *config, size_t *workspace_bytes)
{
    if (!evl_api_image(source) || !gaussian_config_valid(config, source) ||
            !evl_api_array(workspace_bytes, 1, sizeof(*workspace_bytes)) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), source, sizeof(*source)) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), source->data, source->size_bytes) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), config, sizeof(*config)) ||
            (config->common.mask &&
             (evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), config->common.mask, sizeof(*config->common.mask)) ||
              evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), config->common.mask->data, config->common.mask->size_bytes)))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config->common.offset < INT32_MIN + 255 || config->common.offset > INT32_MAX - 255) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    int32_t multiplier, add;
    if (!gaussian_q16(source, config, &multiplier, &add)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    *workspace_bytes = config->common.radius == 2 ? (size_t)source->width * GRAY5_ROWS :
                       (size_t)source->width * sizeof(uint16_t) + GAUSSIAN_ROW_ALIGNMENT - 1;
    return ESP_VISION_LIBS_OK;
}

typedef struct {
    const esp_vision_libs_filter_config_t *common;
    int32_t multiplier, add;
    bool unsharp;
} gray5_filter_t;

typedef void gray5_span_fn(const uint8_t *const rows[5], uint8_t *out, size_t width,
                           size_t begin, size_t end, const gray5_filter_t *filter);

static inline unsigned binomial5(unsigned a, unsigned b, unsigned c, unsigned d, unsigned e)
{
    return a + e + 4 * (b + d) + 6 * c;
}

static inline unsigned gray5_column(const uint8_t *const rows[5], size_t x, bool gaussian)
{
    const unsigned a = rows[0][x], b = rows[1][x], c = rows[2][x], d = rows[3][x], e = rows[4][x];
    return gaussian ? binomial5(a, b, c, d, e) : a + b + c + d + e;
}

static inline __attribute__((always_inline)) void gray5_span(
    const uint8_t *const rows[5], uint8_t *out, size_t width, size_t begin, size_t end,
    const gray5_filter_t *filter, bool gaussian)
{
    const size_t last = width - 1;
    // Keep exact column sums for the horizontal pass and apply Q16 only once.
    unsigned a = gray5_column(rows, begin >= 2 ? begin - 2 : 0, gaussian);
    unsigned b = gray5_column(rows, begin ? begin - 1 : 0, gaussian);
    unsigned c = gray5_column(rows, begin, gaussian);
    unsigned d = gray5_column(rows, begin < last ? begin + 1 : last, gaussian);
    unsigned partial = a + b + c + d;
    for (size_t x = begin; x < end; ++x) {
        const unsigned e = gray5_column(rows, x + 2 < last ? x + 2 : last, gaussian);
        int sum = gaussian ? binomial5(a, b, c, d, e) : partial + e;
        if (gaussian && filter->unsharp) {
            sum -= 512 * rows[2][x];
        }
        const int32_t fixed = sum * filter->multiplier + filter->add;
        int pixel = fixed > 0 ? fixed / 65536 : 0;
        pixel = pixel > 255 ? 255 : pixel;
        if (filter->common->threshold) {
            pixel = ((pixel - filter->common->offset < rows[2][x]) ^ filter->common->invert) ? 255 : 0;
        }
        out[x] = pixel;
        partial = partial + e - a;
        a = b;
        b = c;
        c = d;
        d = e;
    }
}

static void mean_gray5_span(const uint8_t *const rows[5], uint8_t *out, size_t width,
                            size_t begin, size_t end, const gray5_filter_t *filter)
{
    gray5_span(rows, out, width, begin, end, filter, false);
}

static void gaussian_gray5_span(const uint8_t *const rows[5], uint8_t *out, size_t width,
                                size_t begin, size_t end, const gray5_filter_t *filter)
{
    gray5_span(rows, out, width, begin, end, filter, true);
}

static inline bool gray5_selected(const esp_vision_libs_image_view_t *mask, const uint8_t *bitmap,
                                  size_t x, size_t y)
{
    return bitmap ? ((bitmap[x / 8] >> (x % 8)) & 1) != 0 : evl_image_mask_pixel(mask, x, y);
}

static void gray5_masked_row(const uint8_t *const rows[5], uint8_t *out, size_t width,
                             size_t begin, size_t end, size_t y, const gray5_filter_t *filter,
                             gray5_span_fn *span)
{
    const esp_vision_libs_image_view_t *mask = filter->common->mask;
    if (!mask) {
        span(rows, out, width, begin, end, filter);
        return;
    }
    const uint8_t *bitmap = mask->format == ESP_VISION_LIBS_GRAY1 ?
                            (const uint8_t *)mask->data + y * mask->stride_bytes : NULL;
    while (begin < end) {
        if (!gray5_selected(mask, bitmap, begin, y)) {
            out[begin] = rows[2][begin];
            ++begin;
            continue;
        }
        size_t stop = begin + 1;
        while (stop < end && gray5_selected(mask, bitmap, stop, y)) {
            ++stop;
        }
        span(rows, out, width, begin, stop, filter);
        begin = stop;
    }
}

static void gray5_rows(const esp_vision_libs_image_view_t *source, const esp_vision_libs_rect_t *roi,
                       const gray5_filter_t *filter, gray5_span_fn *span, uint8_t *scratch,
                       esp_vision_libs_image_buffer_t *destination)
{
    const size_t width = source->width, height = source->height;
    const size_t x0 = roi ? (size_t)roi->x : 0, y0 = roi ? (size_t)roi->y : 0;
    const size_t x1 = roi ? x0 + (size_t)roi->width : width;
    const size_t y1 = roi ? y0 + (size_t)roi->height : height;
    const size_t src_stride = source->stride_bytes, dst_stride = destination->stride_bytes;
    const uint8_t *input = source->data;
    uint8_t *output = destination->data;
    const bool in_place = input == output;
    uint64_t last_yield = evl_port_now_us();
    for (size_t y = in_place ? y0 : 0; y < (in_place ? y1 : height); ++y) {
        const uint8_t *center = input + y * src_stride;
        uint8_t *out = in_place ? scratch + (y % GRAY5_ROWS) * width : output + y * dst_stride;
        if (y >= y0 && y < y1) {
            const size_t y_m2 = y >= 2 ? y - 2 : 0;
            const size_t y_p2 = y + 2 < height ? y + 2 : height - 1;
            const uint8_t *rows[] = {input + y_m2 * src_stride, y ? center - src_stride : center, center,
                                     y + 1 < height ? center + src_stride : center, input + y_p2 * src_stride
                                    };
            gray5_masked_row(rows, out, width, x0, x1, y, filter, span);
            if (!in_place) {
                memcpy(out, center, x0);
                memcpy(out + x1, center + x1, width - x1);
            } else if (y >= y0 + 2) {
                // The current window has finished its last read from this source row.
                const size_t done = y - 2;
                memcpy(output + done * dst_stride + x0, scratch + (done % GRAY5_ROWS) * width + x0, x1 - x0);
            }
        } else {
            memcpy(out, center, width);
        }
        const uint64_t now = evl_port_now_us();
        if (now - last_yield >= UINT64_C(10000)) {
            evl_port_yield();
            last_yield = evl_port_now_us();
        }
    }
    if (in_place) {
        for (size_t y = y1 - y0 > 2 ? y1 - 2 : y0; y < y1; ++y) {
            memcpy(output + y * dst_stride + x0, scratch + (y % GRAY5_ROWS) * width + x0, x1 - x0);
        }
    }
}

static esp_vision_libs_status_t gray5_run(
    esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi, const void *config, size_t config_size, const gray5_filter_t *filter,
    gray5_span_fn *span, esp_vision_libs_image_buffer_t *destination)
{
    const esp_vision_libs_image_view_t *mask = filter->common->mask;
    if (source->width != destination->width || source->height != destination->height ||
            source->format != destination->format || filter->common->offset < INT32_MIN + 255 ||
            filter->common->offset > INT32_MAX - 255) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_pair(source, roi, destination, config, config_size, mask, true);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!evl_image_capacity(destination)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_context_overlaps(context, source->data, source->size_bytes) ||
            evl_context_overlaps(context, destination->data, destination->capacity_bytes) ||
            (mask && evl_context_overlaps(context, mask->data, mask->size_bytes))) {
        status = ESP_VISION_LIBS_INVALID_ARGUMENT;
    } else {
        const evl_workspace_mark_t mark = evl_workspace_mark(context);
        void *scratch = NULL;
        if (source->data == destination->data) {
            const size_t bytes = (size_t)source->width * GRAY5_ROWS;
            const evl_pool_t pool = evl_workspace_available(context, EVL_POOL_INTERNAL, 1) >= bytes ?
                                    EVL_POOL_INTERNAL : EVL_POOL_PSRAM;
            status = evl_workspace_alloc(context, pool, bytes, 1, &scratch);
        }
        if (status == ESP_VISION_LIBS_OK) {
            gray5_rows(source, roi, filter, span, scratch, destination);
            status = evl_workspace_restore(context, mark);
        }
    }
    evl_context_leave(context);
    return status;
}

static void gaussian_gray3(const esp_vision_libs_image_view_t *source,
                           const esp_vision_libs_rect_t *roi, const esp_vision_libs_gaussian_config_t *config,
                           int32_t multiplier, int32_t add, uint16_t *previous,
                           esp_vision_libs_image_buffer_t *destination)
{
#if defined(ESP_VISION_LIBS_RISCV_PIE)
    if (!roi && !config->unsharp && !config->common.threshold && multiplier == 4096 && add == 0 &&
            evl_pie_gaussian_gray3(source, (uint8_t *)previous, destination)) {
        return;
    }
#endif
    const uint8_t *pixels = source->data;
    uint8_t *output = destination->data;
    const uint32_t x0 = roi ? (uint32_t)roi->x : 0;
    const uint32_t y0 = roi ? (uint32_t)roi->y : 0;
    const uint32_t x1 = roi ? x0 + (uint32_t)roi->width : source->width;
    const uint32_t y1 = roi ? y0 + (uint32_t)roi->height : source->height;
    const int unsharp = config->unsharp ? 32 : 0;
    uint64_t last_yield = evl_port_now_us();
    for (uint32_t y = 0; y < source->height; ++y) {
        const uint8_t *current = pixels + (size_t)y * source->stride_bytes;
        const uint8_t *below = y + 1 < source->height ? current + source->stride_bytes : current;
        uint8_t *out = output + (size_t)y * destination->stride_bytes;
        const bool active_row = y >= y0 && y < y1;
        int center = current[0], left = center;
        int bottom = below[0], bottom_left = bottom;
        for (uint32_t x = 0; x < source->width; ++x) {
            uint32_t next = x + (x + 1 < source->width);
            int right = current[next], bottom_right = below[next];
            int middle = left + 2 * center + right;
            int upper = y ? previous[x] : middle;
            previous[x] = middle;
            if (active_row && x >= x0 && x < x1) {
                // Keep both passes exact until the legacy Q16 quantization step.
                int lower = bottom_left + 2 * bottom + bottom_right;
                int acc = upper + 2 * middle + lower - unsharp * center;
                int32_t fixed = acc * multiplier + add;
                int pixel = fixed > 0 ? fixed / 65536 : 0;
                pixel = pixel > 255 ? 255 : pixel;
                if (config->common.threshold) {
                    pixel = (((pixel - config->common.offset) < center) ^ config->common.invert) ? 255 : 0;
                }
                out[x] = pixel;
            } else {
                out[x] = center;
            }
            // Carry the original left neighbors even when out aliases current.
            left = center;
            center = right;
            bottom_left = bottom;
            bottom = bottom_right;
        }
        uint64_t now = evl_port_now_us();
        if (now - last_yield >= UINT64_C(10000)) {
            evl_port_yield();
            last_yield = evl_port_now_us();
        }
    }
}

static esp_vision_libs_status_t gaussian_gray3_run(
    esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_gaussian_config_t *config,
    int32_t multiplier, int32_t add, esp_vision_libs_image_buffer_t *destination)
{
    if (source->width != destination->width || source->height != destination->height ||
            source->format != destination->format || config->common.offset < INT32_MIN + 255 ||
            config->common.offset > INT32_MAX - 255) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_pair(source, roi, destination, config, sizeof(*config), NULL, true);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!evl_image_capacity(destination)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_context_overlaps(context, destination->data, destination->capacity_bytes) ||
            evl_context_overlaps(context, source->data, source->size_bytes)) {
        status = ESP_VISION_LIBS_INVALID_ARGUMENT;
    } else {
        const size_t bytes = (size_t)source->width * sizeof(uint16_t);
        const evl_workspace_mark_t mark = evl_workspace_mark(context);
        const evl_pool_t pool = evl_workspace_available(context, EVL_POOL_INTERNAL, GAUSSIAN_ROW_ALIGNMENT) >= bytes ?
                                EVL_POOL_INTERNAL : EVL_POOL_PSRAM;
        void *row;
        status = evl_workspace_alloc(context, pool, bytes, GAUSSIAN_ROW_ALIGNMENT, &row);
        if (status == ESP_VISION_LIBS_OK) {
            gaussian_gray3(source, roi, config, multiplier, add, row, destination);
            status = evl_workspace_restore(context, mark);
        }
    }
    evl_context_leave(context);
    return status;
}

esp_vision_libs_status_t esp_vision_libs_image_filter_workspace(
    esp_vision_libs_filter_workspace_kind_t kind,
    const esp_vision_libs_image_view_t *source, uint32_t radius,
    const esp_vision_libs_image_view_t *mask, size_t *workspace_bytes)
{
    size_t area;
    const size_t kernel_limit = kind >= ESP_VISION_LIBS_FILTER_ERODE_DILATE ? INT_MAX : INT32_MAX / 255;
    if (!evl_api_enum(kind, ESP_VISION_LIBS_FILTER_HAT) || !evl_api_image(source) ||
            !evl_api_mask(mask, source->width, source->height) ||
            !evl_api_window(radius, &area) || area > kernel_limit ||
            ((kind == ESP_VISION_LIBS_FILTER_GAUSSIAN || kind == ESP_VISION_LIBS_FILTER_LAPLACIAN) && radius > 15) ||
            !evl_api_array(workspace_bytes, 1, sizeof(*workspace_bytes)) ||
            (uintptr_t)workspace_bytes % _Alignof(size_t) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), source, sizeof(*source)) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), source->data, source->size_bytes) ||
            (mask && (evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), mask, sizeof(*mask)) ||
                      evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), mask->data, mask->size_bytes)))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (source->format > ESP_VISION_LIBS_RGB565_LE ||
            (kind == ESP_VISION_LIBS_FILTER_HISTEQ && source->format == ESP_VISION_LIBS_GRAY1)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (kind == ESP_VISION_LIBS_FILTER_HISTEQ && source->format == ESP_VISION_LIBS_GRAY8 && !mask) {
        *workspace_bytes = 256 * sizeof(uint32_t) + _Alignof(uint32_t) - 1;
        return ESP_VISION_LIBS_OK;
    }
    if (kind == ESP_VISION_LIBS_FILTER_MEAN) {
        if (radius == 1 && source->format == ESP_VISION_LIBS_RGB565_LE) {
            return esp_vision_libs_image_rgb565_mean3_workspace(source, workspace_bytes);
        }
        if (radius == 2 && source->format == ESP_VISION_LIBS_GRAY8) {
            *workspace_bytes = (size_t)source->width * GRAY5_ROWS;
            return ESP_VISION_LIBS_OK;
        }
    }
    return evl_imlib_filter_workspace(kind, source, radius, area, mask, workspace_bytes);
}

esp_vision_libs_status_t esp_vision_libs_image_binary(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_binary_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_thresholds(&config->thresholds) &&
            evl_api_mask(config->mask, source->width, source->height))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_pointwise_binary(context, source, roi, config, destination);
    if (status != ESP_VISION_LIBS_UNSUPPORTED || !context) {
        return status;
    }
    return evl_image_backend_filter_run(context, FILTER_BINARY, source, roi, config, sizeof(*config), destination);
}

#if defined(__GNUC__)
/* Public image descriptors may point into byte-array storage. */
typedef uint32_t invert_word_t __attribute__((__may_alias__));
#endif

static void invert_span(const uint8_t *in, uint8_t *out, size_t bytes, bool use_pie)
{
#if defined(ESP_VISION_LIBS_XTENSA_PIE_INVERT)
    // Equal offsets let one scalar prefix align both pointers. Keep
    // at least four full vectors and never read outside the visible span.
    const size_t prefix = (-(uintptr_t)in) & 15U;
    if (use_pie && bytes >= prefix + 64 && !(((uintptr_t)in ^ (uintptr_t)out) & 15U)) {
        for (size_t i = 0; i < prefix; ++i) {
            out[i] = (uint8_t)~in[i];
        }
        in += prefix;
        out += prefix;
        bytes -= prefix;
        const size_t vector_bytes = bytes & ~(size_t)15;
        evl_xtensa_pie_invert_blocks(in, out, vector_bytes);
        in += vector_bytes;
        out += vector_bytes;
        bytes -= vector_bytes;
    }
#else
    (void)use_pie;
#endif
    size_t x = 0;
#if defined(__GNUC__)
    if (!(((uintptr_t)in | (uintptr_t)out) & 3)) {
        const invert_word_t *input = (const invert_word_t *)in;
        invert_word_t *output = (invert_word_t *)out;
        const size_t words = bytes / sizeof(*input);
        size_t word = 0;
        // Aligned word lvalues avoid out-of-line memcpy calls on Xtensa.
        for (; words - word >= 4; word += 4) {
            const uint32_t first = ~input[word];
            const uint32_t second = ~input[word + 1];
            const uint32_t third = ~input[word + 2];
            const uint32_t fourth = ~input[word + 3];
            output[word] = first;
            output[word + 1] = second;
            output[word + 2] = third;
            output[word + 3] = fourth;
        }
        for (; word < words; ++word) {
            output[word] = ~input[word];
        }
        x = word * sizeof(*input);
    }
#endif
    for (; x < bytes; ++x) {
        out[x] = ~in[x];
    }
}

static void invert_image(const esp_vision_libs_image_view_t *source, esp_vision_libs_image_buffer_t *destination)
{
    const size_t row_bytes = evl_image_row_bytes(source->width, source->format);
    const bool binary = source->format == ESP_VISION_LIBS_GRAY1;
    const unsigned tail_bits = binary ? source->width % 8 : 0;
    const size_t bytes = binary ? source->width / 8 : row_bytes;
    bool use_pie = false;
#if defined(ESP_VISION_LIBS_XTENSA_PIE_INVERT)
    use_pie = evl_xtensa_pie_task_allowed();
#endif
    if (source->stride_bytes == bytes && destination->stride_bytes == bytes) {
        invert_span(source->data, destination->data, bytes * source->height, use_pie);
        return;
    }
    for (uint32_t y = 0; y < source->height; ++y) {
        const uint8_t *in = (const uint8_t *)source->data + (size_t)y * source->stride_bytes;
        uint8_t *out = (uint8_t *)destination->data + (size_t)y * destination->stride_bytes;
        invert_span(in, out, bytes, use_pie);
        if (tail_bits) {
            const unsigned mask = (1U << tail_bits) - 1;
            out[bytes] = (out[bytes] & ~mask) | (~in[bytes] & mask);
        }
    }
}

static void invert_region(const esp_vision_libs_image_view_t *source,
                          const esp_vision_libs_rect_t *roi,
                          const esp_vision_libs_image_view_t *mask,
                          esp_vision_libs_image_buffer_t *destination)
{
    const uint32_t x0 = roi ? (uint32_t)roi->x : 0;
    const uint32_t y0 = roi ? (uint32_t)roi->y : 0;
    const uint32_t x1 = roi ? x0 + roi->width : source->width;
    const uint32_t y1 = roi ? y0 + roi->height : source->height;
    if (source->data != destination->data) {
        evl_image_copy_rows(source, 0, 0, destination);
    }
    if (!mask && source->format != ESP_VISION_LIBS_GRAY1) {
        const size_t bytes = source->format == ESP_VISION_LIBS_RGB565_LE ? 2 : 1;
        for (uint32_t y = y0; y < y1; ++y) {
            uint8_t *out = (uint8_t *)destination->data + (size_t)y * destination->stride_bytes + x0 * bytes;
            invert_span(out, out, (x1 - x0) * bytes, false);
        }
        return;
    }
    for (uint32_t y = y0; y < y1; ++y) {
        for (uint32_t x = x0; x < x1; ++x) {
            if (!mask || evl_image_mask_pixel(mask, x, y)) {
                evl_image_write_native(destination, x, y, ~evl_image_read_native(source, x, y));
            }
        }
    }
}

esp_vision_libs_status_t esp_vision_libs_image_invert(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_mask_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_mask(config->mask, source->width, source->height))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (source->width != destination->width || source->height != destination->height ||
            source->format != destination->format) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_pair(source, roi, destination, config, sizeof(*config), config->mask, true);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (source->format > ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const bool full = !roi || (roi->x == 0 && roi->y == 0 && (uint32_t)roi->width == source->width &&
                               (uint32_t)roi->height == source->height);
    const bool whole_unmasked = full && !config->mask;
    if (!context && (!whole_unmasked || source->data != destination->data)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!evl_image_capacity(destination)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    if (context) {
        status = evl_context_enter(context);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
        if (evl_context_overlaps(context, source->data, source->size_bytes) ||
                evl_context_overlaps(context, destination->data, destination->capacity_bytes) ||
                (config->mask && evl_context_overlaps(context, config->mask->data, config->mask->size_bytes))) {
            evl_context_leave(context);
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    if (whole_unmasked) {
        invert_image(source, destination);
    } else {
        invert_region(source, roi, config->mask, destination);
    }
    if (context) {
        evl_context_leave(context);
    }
    return ESP_VISION_LIBS_OK;
}

static esp_vision_libs_status_t gray8_histeq(esp_vision_libs_context_t context,
                                             const esp_vision_libs_image_view_t *source, const esp_vision_libs_rect_t *roi,
                                             const esp_vision_libs_histeq_config_t *config, esp_vision_libs_image_buffer_t *destination)
{
    if (source->width != destination->width || source->height != destination->height ||
            source->format != destination->format) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_pair(source, roi, destination, config, sizeof(*config), NULL, true);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!evl_image_capacity(destination)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_context_overlaps(context, source->data, source->size_bytes) ||
            evl_context_overlaps(context, destination->data, destination->capacity_bytes)) {
        evl_context_leave(context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }

    const evl_workspace_mark_t mark = evl_workspace_mark(context);
    const size_t bytes = 256 * sizeof(uint32_t), alignment = _Alignof(uint32_t);
    const evl_pool_t pool = evl_workspace_available(context, EVL_POOL_INTERNAL, alignment) >= bytes ?
                            EVL_POOL_INTERNAL : EVL_POOL_PSRAM;
    void *memory = NULL;
    status = evl_workspace_alloc(context, pool, bytes, alignment, &memory);
    if (status == ESP_VISION_LIBS_OK) {
        uint32_t *map = memory;
        // The legacy operation measures the entire frame and only commits ROI.
        evl_image_gray8_counts(source, NULL, NULL, map);
        const float scale = 255 / (float)(source->width * source->height);
        // Pack the byte lookup into consumed counts, leaving future counts untouched.
        uint8_t *lut = memory;
        uint32_t sum = 0;
        for (size_t i = 0; i < 256; ++i) {
            sum += map[i];
            lut[i] = (uint8_t)(uint32_t)(scale * sum);
        }
        const size_t width = source->width, height = source->height;
        const size_t x0 = roi ? (size_t)roi->x : 0, y0 = roi ? (size_t)roi->y : 0;
        const size_t x1 = roi ? x0 + (size_t)roi->width : width;
        const size_t y1 = roi ? y0 + (size_t)roi->height : height;
        const bool in_place = source->data == destination->data;
        uint64_t last_yield = evl_port_now_us();
        for (size_t y = 0; y < height; ++y) {
            const uint8_t *input = (const uint8_t *)source->data + y * source->stride_bytes;
            uint8_t *output = (uint8_t *)destination->data + y * destination->stride_bytes;
            if (y >= y0 && y < y1) {
                if (!in_place) {
                    memcpy(output, input, x0);
                    memcpy(output + x1, input + x1, width - x1);
                }
                size_t x = x0;
                for (; x1 - x >= 4; x += 4) {
                    const uint8_t a = lut[input[x]], b = lut[input[x + 1]];
                    const uint8_t c = lut[input[x + 2]], d = lut[input[x + 3]];
                    output[x] = a;
                    output[x + 1] = b;
                    output[x + 2] = c;
                    output[x + 3] = d;
                }
                for (; x < x1; ++x) {
                    output[x] = lut[input[x]];
                }
            } else if (!in_place) {
                memcpy(output, input, width);
            }
            const uint64_t now = evl_port_now_us();
            if (now - last_yield >= UINT64_C(10000)) {
                evl_port_yield();
                last_yield = evl_port_now_us();
            }
        }
        status = evl_workspace_restore(context, mark);
    }
    evl_context_leave(context);
    return status;
}

esp_vision_libs_status_t esp_vision_libs_image_histeq(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_histeq_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            isfinite(config->clip_limit) &&
            evl_api_mask(config->mask, source->width, source->height))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (source->format == ESP_VISION_LIBS_GRAY8 && !config->adaptive && !config->mask) {
        return gray8_histeq(context, source, roi, config, destination);
    }
    return evl_image_backend_filter_run(context, FILTER_HISTEQ, source, roi, config, sizeof(*config), destination);
}

esp_vision_libs_status_t esp_vision_libs_image_mean(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_filter_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_filter(config, source))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (source->format == ESP_VISION_LIBS_GRAY8 && config->radius == 2) {
        const gray5_filter_t filter = {.common = config, .multiplier = 65536 / 25};
        return gray5_run(context, source, roi, config, sizeof(*config), &filter, mean_gray5_span, destination);
    }
    esp_vision_libs_status_t status = evl_image_gray3_filter_run(context, FILTER_MEAN, source, roi, config, sizeof(*config), destination);
    return status == ESP_VISION_LIBS_UNSUPPORTED ?
           evl_image_backend_filter_run(context, FILTER_MEAN, source, roi, config, sizeof(*config), destination) : status;
}

esp_vision_libs_status_t esp_vision_libs_image_median(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_median_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_filter(&config->common, source) &&
            evl_api_unit(config->percentile))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_gray3_filter_run(context, FILTER_MEDIAN, source, roi, config, sizeof(*config), destination);
    return status == ESP_VISION_LIBS_UNSUPPORTED ?
           evl_image_backend_filter_run(context, FILTER_MEDIAN, source, roi, config, sizeof(*config), destination) : status;
}

esp_vision_libs_status_t esp_vision_libs_image_mode(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_filter_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_filter(config, source))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_gray3_filter_run(context, FILTER_MODE, source, roi, config, sizeof(*config), destination);
    return status == ESP_VISION_LIBS_UNSUPPORTED ?
           evl_image_backend_filter_run(context, FILTER_MODE, source, roi, config, sizeof(*config), destination) : status;
}

esp_vision_libs_status_t esp_vision_libs_image_midpoint(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_midpoint_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_filter(&config->common, source) &&
            evl_api_unit(config->bias))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_gray3_filter_run(context, FILTER_MIDPOINT, source, roi, config, sizeof(*config), destination);
    return status == ESP_VISION_LIBS_UNSUPPORTED ?
           evl_image_backend_filter_run(context, FILTER_MIDPOINT, source, roi, config, sizeof(*config), destination) : status;
}

esp_vision_libs_status_t esp_vision_libs_image_convolve(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_convolve_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_filter(&config->common, source) &&
            isfinite(config->multiplier) &&
            isfinite(config->add) &&
            evl_api_array(config->kernel, config->kernel_count, sizeof(*config->kernel)))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    size_t area = 0;
    if (!evl_api_window(config->common.radius, &area) || config->kernel_count != area) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_image_backend_filter_run(context, FILTER_CONVOLVE, source, roi, config, sizeof(*config), destination);
}

esp_vision_libs_status_t esp_vision_libs_image_gaussian(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_gaussian_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_destination(destination) &&
            gaussian_config_valid(config, source))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    int32_t multiplier, add;
    if (gaussian_q16(source, config, &multiplier, &add)) {
        if (config->common.radius == 2) {
            const gray5_filter_t filter = {&config->common, multiplier, add, config->unsharp};
            return gray5_run(context, source, roi, config, sizeof(*config), &filter, gaussian_gray5_span, destination);
        }
        return gaussian_gray3_run(context, source, roi, config, multiplier, add, destination);
    }
    return evl_image_backend_filter_run(context, FILTER_GAUSSIAN, source, roi, config, sizeof(*config), destination);
}

esp_vision_libs_status_t esp_vision_libs_image_laplacian(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_laplacian_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_filter(&config->common, source) &&
            isfinite(config->multiplier) &&
            isfinite(config->add))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_image_backend_filter_run(context, FILTER_LAPLACIAN, source, roi, config, sizeof(*config), destination);
}

esp_vision_libs_status_t esp_vision_libs_image_bilateral(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_bilateral_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_filter(&config->common, source) &&
            evl_api_positive(config->color_sigma) &&
            evl_api_positive(config->space_sigma))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_image_backend_filter_run(context, FILTER_BILATERAL, source, roi, config, sizeof(*config), destination);
}

esp_vision_libs_status_t esp_vision_libs_image_erode(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_morphology_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_mask(config->mask, source->width, source->height))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    size_t area = 0;
    if (!evl_api_window(config->radius, &area) || config->threshold > area) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_gray3_filter_run(context, FILTER_ERODE, source, roi, config, sizeof(*config), destination);
    return status == ESP_VISION_LIBS_UNSUPPORTED ?
           evl_image_backend_filter_run(context, FILTER_ERODE, source, roi, config, sizeof(*config), destination) : status;
}

esp_vision_libs_status_t esp_vision_libs_image_dilate(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_morphology_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_mask(config->mask, source->width, source->height))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    size_t area = 0;
    if (!evl_api_window(config->radius, &area) || config->threshold > area) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_gray3_filter_run(context, FILTER_DILATE, source, roi, config, sizeof(*config), destination);
    return status == ESP_VISION_LIBS_UNSUPPORTED ?
           evl_image_backend_filter_run(context, FILTER_DILATE, source, roi, config, sizeof(*config), destination) : status;
}

esp_vision_libs_status_t esp_vision_libs_image_open(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_morphology_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_mask(config->mask, source->width, source->height))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    size_t area = 0;
    if (!evl_api_window(config->radius, &area) || config->threshold > area) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_gray3_filter_run(context, FILTER_OPEN, source, roi, config, sizeof(*config), destination);
    return status == ESP_VISION_LIBS_UNSUPPORTED ?
           evl_image_backend_filter_run(context, FILTER_OPEN, source, roi, config, sizeof(*config), destination) : status;
}

esp_vision_libs_status_t esp_vision_libs_image_close(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_morphology_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_mask(config->mask, source->width, source->height))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    size_t area = 0;
    if (!evl_api_window(config->radius, &area) || config->threshold > area) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_gray3_filter_run(context, FILTER_CLOSE, source, roi, config, sizeof(*config), destination);
    return status == ESP_VISION_LIBS_UNSUPPORTED ?
           evl_image_backend_filter_run(context, FILTER_CLOSE, source, roi, config, sizeof(*config), destination) : status;
}

esp_vision_libs_status_t esp_vision_libs_image_top_hat(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_morphology_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_mask(config->mask, source->width, source->height))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    size_t area = 0;
    if (!evl_api_window(config->radius, &area) || config->threshold > area) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_gray3_filter_run(context, FILTER_TOP_HAT, source, roi, config, sizeof(*config), destination);
    return status == ESP_VISION_LIBS_UNSUPPORTED ?
           evl_image_backend_filter_run(context, FILTER_TOP_HAT, source, roi, config, sizeof(*config), destination) : status;
}

esp_vision_libs_status_t esp_vision_libs_image_black_hat(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_morphology_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_mask(config->mask, source->width, source->height))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    size_t area = 0;
    if (!evl_api_window(config->radius, &area) || config->threshold > area) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_gray3_filter_run(context, FILTER_BLACK_HAT, source, roi, config, sizeof(*config), destination);
    return status == ESP_VISION_LIBS_UNSUPPORTED ?
           evl_image_backend_filter_run(context, FILTER_BLACK_HAT, source, roi, config, sizeof(*config), destination) : status;
}

typedef struct {
    uint16_t magnitude;
    uint8_t direction;
} canny_gradient_t;

static size_t canny_workspace_bytes(const esp_vision_libs_image_view_t *source, const esp_vision_libs_rect_t *roi)
{
    const size_t width = roi ? (size_t)roi->width : source->width;
    const size_t height = roi ? (size_t)roi->height : source->height;
    const size_t smooth = (size_t)source->width * sizeof(uint16_t);
    const size_t gradients = width > 2 && height > 2 ? 3 * width * sizeof(canny_gradient_t) : 0;
    return smooth > gradients ? smooth : gradients;
}

esp_vision_libs_status_t esp_vision_libs_image_canny_workspace(
    const esp_vision_libs_image_view_t *source, const esp_vision_libs_rect_t *roi, size_t *workspace_bytes)
{
    if (!evl_api_image(source) || !evl_api_roi(roi, source->width, source->height) ||
            !evl_api_array(workspace_bytes, 1, sizeof(*workspace_bytes)) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), source, sizeof(*source)) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), source->data, source->size_bytes) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), roi, sizeof(*roi))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (source->format != ESP_VISION_LIBS_GRAY8) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    *workspace_bytes = canny_workspace_bytes(source, roi) + GAUSSIAN_ROW_ALIGNMENT - 1;
    return ESP_VISION_LIBS_OK;
}

static uint8_t canny_direction(int vx, int vy)
{
    if (!vx) {
        return vy ? 2 : 0;
    }

    /* Compare the Sobel ratio against tan(20°, 22°, 67°, 68°) in Q16.
     * Negative vx reflects the angle about 90°. Keep the original atan2f
     * within a small band around each transition to preserve its rounding. */
    const int horizontal = abs(vx);
    const int scaled_vertical = abs(vy) * 65536;
    const int lower = horizontal * (vx > 0 ? 26478 : 23853);
    const int upper = horizontal * (vx > 0 ? 154393 : 162207);
    const int margin = horizontal * 16;
    if (scaled_vertical < lower - margin) {
        return 0;
    }
    if (scaled_vertical > upper + margin) {
        return 2;
    }
    if (scaled_vertical > lower + margin && scaled_vertical < upper - margin) {
        return vx > 0 ? 1 : 3;
    }

    const float degrees = fabsf(atan2f(vy, vx) * 180.0f / 3.14159265358979323846f);
    if (degrees < 22.0f || degrees >= 160.0f) {
        return 0;
    }
    if (degrees < 67.0f) {
        return 1;
    }
    return degrees < 112.0f ? 2 : 3;
}

static void canny_gradient_row(const uint8_t *center, size_t stride, size_t width, int low_squared, canny_gradient_t *output)
{
    const uint8_t *top = center - stride, *bottom = center + stride;
    output[0].magnitude = 0;
    for (size_t x = 1; x + 1 < width; ++x) {
        const int tl = top[x - 1], tr = top[x + 1], bl = bottom[x - 1], br = bottom[x + 1];
        const int vx = (tl - tr) + 2 * (center[x - 1] - center[x + 1]) + (bl - br);
        const int vy = (tl + 2 * top[x] + tr) - (bl + 2 * bottom[x] + br);
        const int squared = vx * vx + vy * vy;
        // A gradient below low cannot survive suppression or support a weak
        // neighbor. Every retained center strictly exceeds it. Keep ties.
        if (squared < low_squared) {
            output[x].magnitude = 0;
            continue;
        }
        output[x].magnitude = (uint16_t)sqrtf(squared);
        output[x].direction = canny_direction(vx, vy);
    }
    output[width - 1].magnitude = 0;
}

static void canny_edges_row(const canny_gradient_t *const rows[3], uint8_t *output, size_t width,
                            int low, int high)
{
    static const int8_t comparison[4][2][2] = {
        {{1, -1}, {1, 1}}, {{0, 1}, {2, -1}}, {{0, 0}, {2, 0}}, {{0, -1}, {2, 1}},
    };
    const canny_gradient_t *prev = rows[0], *center = rows[1], *next = rows[2];
    output[0] = 0;
    for (ptrdiff_t x = 1; x + 1 < (ptrdiff_t)width; ++x) {
        const int g = center[x].magnitude;
        output[x] = 0;
        if (g < low || (g < high &&
                        prev[x - 1].magnitude < high && prev[x].magnitude < high && prev[x + 1].magnitude < high &&
                        center[x - 1].magnitude < high && center[x + 1].magnitude < high &&
                        next[x - 1].magnitude < high && next[x].magnitude < high && next[x + 1].magnitude < high)) {
            continue;
        }
        const int8_t (*neighbors)[2] = comparison[center[x].direction];
        if (g > rows[neighbors[0][0]][x + neighbors[0][1]].magnitude &&
                g > rows[neighbors[1][0]][x + neighbors[1][1]].magnitude) {
            output[x] = 255;
        }
    }
    output[width - 1] = 0;
}

static void canny_gray8(const esp_vision_libs_image_view_t *source, const esp_vision_libs_rect_t *roi,
                        const esp_vision_libs_edges_config_t *config, esp_vision_libs_image_buffer_t *destination,
                        void *scratch)
{
    const esp_vision_libs_gaussian_config_t smoothing = {.common.radius = 1, .multiplier = 1};
    // The original Canny smooths the entire image, including outside its ROI.
    gaussian_gray3(source, NULL, &smoothing, 4096, 0, scratch, destination);
    const size_t stride = destination->stride_bytes;
    const size_t width = roi ? (size_t)roi->width : source->width;
    const size_t height = roi ? (size_t)roi->height : source->height;
    uint8_t *pixels = destination->data;
    if (roi) {
        pixels += (size_t)roi->y * stride + roi->x;
    }
    if (width < 3 || height < 3) {
        for (size_t y = 0; y < height; ++y) {
            memset(pixels + y * stride, 0, width);
        }
        return;
    }

    canny_gradient_t *gradient = scratch;
    canny_gradient_t *prev = gradient, *center = gradient + width, *next = gradient + 2 * width;
    const size_t row_bytes = width * sizeof(*gradient);
    memset(prev, 0, row_bytes);
    const int low_squared = config->low_threshold * config->low_threshold;
    canny_gradient_row(pixels + stride, stride, width, low_squared, center);
    memset(pixels, 0, width);
    uint64_t last_yield = evl_port_now_us();
    for (size_t y = 1; y + 1 < height; ++y) {
        uint8_t *row = pixels + y * stride;
        if (y + 2 < height) {
            canny_gradient_row(row + stride, stride, width, low_squared, next);
        } else {
            memset(next, 0, row_bytes);
        }
        // Both gradients that still need this blurred row are complete.
        const canny_gradient_t *const rows[3] = {prev, center, next};
        canny_edges_row(rows, row, width, config->low_threshold, config->high_threshold);
        canny_gradient_t *reuse = prev;
        prev = center;
        center = next;
        next = reuse;
        const uint64_t now = evl_port_now_us();
        if (now - last_yield >= UINT64_C(10000)) {
            evl_port_yield();
            last_yield = evl_port_now_us();
        }
    }
    memset(pixels + (height - 1) * stride, 0, width);
}

static esp_vision_libs_status_t canny_gray8_run(
    esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_edges_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (source->width != destination->width || source->height != destination->height ||
            source->format != destination->format) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_pair(source, roi, destination, config, sizeof(*config), NULL, true);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!evl_image_capacity(destination)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_context_overlaps(context, destination->data, destination->capacity_bytes) ||
            evl_context_overlaps(context, source->data, source->size_bytes)) {
        status = ESP_VISION_LIBS_INVALID_ARGUMENT;
    } else {
        const size_t bytes = canny_workspace_bytes(source, roi);
        const evl_workspace_mark_t mark = evl_workspace_mark(context);
        const evl_pool_t pool = evl_workspace_available(context, EVL_POOL_INTERNAL, GAUSSIAN_ROW_ALIGNMENT) >= bytes ?
                                EVL_POOL_INTERNAL : EVL_POOL_PSRAM;
        void *scratch;
        status = evl_workspace_alloc(context, pool, bytes, GAUSSIAN_ROW_ALIGNMENT, &scratch);
        if (status == ESP_VISION_LIBS_OK) {
            canny_gray8(source, roi, config, destination, scratch);
            status = evl_workspace_restore(context, mark);
        }
    }
    evl_context_leave(context);
    return status;
}

esp_vision_libs_status_t esp_vision_libs_image_edges(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_edges_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!(context &&
            evl_api_image(source) &&
            evl_api_roi(roi, source->width, source->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_destination(destination) &&
            evl_api_enum(config->method, ESP_VISION_LIBS_EDGE_CANNY) &&
            config->low_threshold >= 0 &&
            config->high_threshold <= 255 &&
            config->low_threshold <= config->high_threshold)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (source->format == ESP_VISION_LIBS_GRAY8) {
        if (config->method == ESP_VISION_LIBS_EDGE_SIMPLE) {
            return evl_image_gray3_filter_run(context, FILTER_EDGES, source, roi, config, sizeof(*config), destination);
        }
        return canny_gray8_run(context, source, roi, config, destination);
    }
    return evl_image_backend_filter_run(context, FILTER_EDGES, source, roi, config, sizeof(*config), destination);
}
