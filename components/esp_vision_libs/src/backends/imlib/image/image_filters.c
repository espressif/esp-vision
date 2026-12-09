/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"
#include "evl_image_internal.h"

typedef struct {
    filter_op_t op;
    const esp_vision_libs_image_view_t *source, *mask;
    const esp_vision_libs_rect_t *roi;
    const void *config;
    esp_vision_libs_image_buffer_t *destination;
} filter_request_t;
static const esp_vision_libs_image_view_t *filter_mask(filter_op_t op, const void *config)
{
    if (op == FILTER_BINARY) {
        return ((const esp_vision_libs_binary_config_t *)config)->mask;
    }
    if (op == FILTER_HISTEQ) {
        return ((const esp_vision_libs_histeq_config_t *)config)->mask;
    }
    if (op >= FILTER_ERODE && op <= FILTER_BLACK_HAT) {
        return ((const esp_vision_libs_morphology_config_t *)config)->mask;
    }
    if (op == FILTER_EDGES) {
        return NULL;
    }
    return ((const esp_vision_libs_filter_config_t *)config)->mask;
}
static bool kernel_safe(const int32_t *kernel, size_t n, float multiplier, float add)
{
    uint64_t bound = 0;
    for (size_t i = 0; i < n; ++i) {
        uint64_t x = kernel[i] < 0 ? -(int64_t)kernel[i] : kernel[i];
        if (x > (uint64_t)INT32_MAX / 255 || bound > (uint64_t)INT32_MAX / 255 - x) {
            return false;
        }
        bound += x;
    }
    return isfinite(multiplier) && isfinite(add) && fabs((double)multiplier) * bound * 255 + fabs((double)add) < INT32_MAX;
}

static bool filter_full_image(const esp_vision_libs_image_view_t *source, const esp_vision_libs_rect_t *roi)
{
    return !roi || (roi->x == 0 && roi->y == 0 && (uint32_t)roi->width == source->width &&
                    (uint32_t)roi->height == source->height);
}

typedef void gray3_row_fn(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                          uint8_t *output, size_t width, size_t begin, size_t end, const void *config);

static void filter_gray3_rows(const filter_request_t *r, gray3_row_fn *filter, const void *config)
{
    const size_t width = r->source->width, height = r->source->height;
    const size_t x0 = r->roi ? (size_t)r->roi->x : 0, y0 = r->roi ? (size_t)r->roi->y : 0;
    const size_t x1 = r->roi ? x0 + (size_t)r->roi->width : width;
    const size_t y1 = r->roi ? y0 + (size_t)r->roi->height : height;
    const size_t in_stride = r->source->stride_bytes, out_stride = r->destination->stride_bytes;
    const uint8_t *input = r->source->data;
    uint8_t *output = r->destination->data;
    const bool in_place = input == output;
    uint8_t *rows = in_place ? fb_alloc(width * 2, FB_ALLOC_NO_HINT) : NULL;
    for (size_t y = 0; y < height; ++y) {
        imlib_poll_events();
        const uint8_t *center = input + y * in_stride;
        uint8_t *row = in_place ? rows + (y & 1) * width : output + y * out_stride;
        if (y >= y0 && y < y1) {
            const uint8_t *top = y ? center - in_stride : center;
            const uint8_t *bottom = y + 1 < height ? center + in_stride : center;
            memcpy(row, center, x0);
            if (r->mask) {
                size_t x = x0;
                while (x < x1) {
                    if (!evl_image_mask_pixel(r->mask, x, y)) {
                        row[x] = center[x];
                        ++x;
                        continue;
                    }
                    size_t end = x + 1;
                    while (end < x1 && evl_image_mask_pixel(r->mask, end, y)) {
                        ++end;
                    }
                    filter(top, center, bottom, row, width, x, end, config);
                    x = end;
                }
            } else {
                filter(top, center, bottom, row, width, x0, x1, config);
            }
            memcpy(row + x1, center + x1, width - x1);
        } else {
            memcpy(row, center, width);
        }
        if (in_place && y) {
            memcpy(output + (y - 1) * out_stride, rows + ((y - 1) & 1) * width, width);
        }
    }
    if (in_place) {
        memcpy(output + (height - 1) * out_stride, rows + ((height - 1) & 1) * width, width);
        fb_free();
    }
}

typedef struct {
    const int32_t *kernel;
    const esp_vision_libs_filter_config_t *common;
    int32_t multiplier, add;
} gray3_convolution_t;

static inline __attribute__((always_inline)) uint8_t convolution_gray3_pixel(
    const uint8_t *top, const uint8_t *center, const uint8_t *bottom, size_t left, size_t x, size_t right,
    const gray3_convolution_t *filter)
{
    const int32_t *k = filter->kernel;
    const int original = center[x];
    const int32_t sum = top[left] * k[0] + top[x] * k[1] + top[right] * k[2] +
                        center[left] * k[3] + original * k[4] + center[right] * k[5] +
                        bottom[left] * k[6] + bottom[x] * k[7] + bottom[right] * k[8];
    const int pixel = __USAT_ASR(sum * filter->multiplier + filter->add, 8, 16);
    if (filter->common->threshold) {
        return ((pixel - filter->common->offset < original) ^ filter->common->invert) ? 255 : 0;
    }
    return pixel;
}

static void convolution_gray3_row(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                                  uint8_t *output, size_t width, size_t begin, size_t end, const void *config)
{
    const gray3_convolution_t *filter = config;
    const size_t last = width - 1;
    if (!begin) {
        output[0] = convolution_gray3_pixel(top, center, bottom, 0, 0, width > 1, filter);
        begin = 1;
    }
    const size_t interior = end < width ? end : last;
    for (size_t x = begin; x < interior; ++x) {
        output[x] = convolution_gray3_pixel(top, center, bottom, x - 1, x, x + 1, filter);
    }
    if (end == width && begin < end) {
        output[last] = convolution_gray3_pixel(top, center, bottom, last - 1, last, last, filter);
    }
}

static uint64_t abs_int32(int32_t value)
{
    return value < 0 ? -(int64_t)value : value;
}

static bool convolution_gray3(const filter_request_t *r, const int32_t *kernel, float multiplier, float add,
                              const esp_vision_libs_filter_config_t *common)
{
    const float scaled_multiplier = 65536.0f * multiplier, scaled_add = 65536.0f * add;
    if (!(scaled_multiplier >= -2147483648.0f && scaled_multiplier < 2147483648.0f &&
            scaled_add >= -2147483648.0f && scaled_add < 2147483648.0f)) {
        return false;
    }
    const gray3_convolution_t filter = {kernel, common, fast_roundf(scaled_multiplier), fast_roundf(scaled_add)};
    uint64_t bound = 0;
    for (size_t i = 0; i < 9; ++i) {
        bound += abs_int32(kernel[i]);
    }
    /* Each term, partial sum and final Q16 expression must fit int32_t. */
    if (bound > INT32_MAX / 255 ||
            bound * 255 * abs_int32(filter.multiplier) + abs_int32(filter.add) > INT32_MAX) {
        return false;
    }
    filter_gray3_rows(r, convolution_gray3_row, &filter);
    return true;
}

static float bilateral_gaussian(float normalized, float sigma)
{
    return fast_expf((normalized * normalized) / (-2.0f * sigma * sigma)) / (fabsf(sigma) * 2.506628f);
}

static inline void bilateral_gray_sample(int intensity, const float *color, float spatial, float *pixels, float *weights)
{
    const float weight = color[-intensity] * spatial;
    *pixels += intensity * weight;
    *weights += weight;
}

static inline __attribute__((always_inline)) uint8_t bilateral_gray3_pixel(
    const uint8_t *top, const uint8_t *center, const uint8_t *bottom, size_t left, size_t x, size_t right,
    const float *color, const float *space, const esp_vision_libs_filter_config_t *config)
{
    const int original = center[x];
    color += original;
    float intensity = 0, weight = 0;
    // Keep the same raster order and floating-point accumulation as imlib.
    bilateral_gray_sample(top[left], color, space[0], &intensity, &weight);
    bilateral_gray_sample(top[x], color, space[1], &intensity, &weight);
    bilateral_gray_sample(top[right], color, space[0], &intensity, &weight);
    bilateral_gray_sample(center[left], color, space[1], &intensity, &weight);
    intensity += original * space[2];
    weight += space[2];
    bilateral_gray_sample(center[right], color, space[1], &intensity, &weight);
    bilateral_gray_sample(bottom[left], color, space[0], &intensity, &weight);
    bilateral_gray_sample(bottom[x], color, space[1], &intensity, &weight);
    bilateral_gray_sample(bottom[right], color, space[0], &intensity, &weight);
    const int pixel = fast_floorf(IM_MIN(IM_DIV(intensity, weight), COLOR_GRAYSCALE_MAX));
    if (config->threshold) {
        return ((pixel - config->offset < original) ^ config->invert) ? 255 : 0;
    }
    return pixel;
}

typedef struct {
    const float *color;
    const esp_vision_libs_filter_config_t *common;
    float space[3];
} gray3_bilateral_t;

static void bilateral_gray3_row(const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
                                uint8_t *output, size_t width, size_t begin, size_t end, const void *config)
{
    const gray3_bilateral_t *f = config;
    const size_t last = width - 1;
    if (!begin) {
        output[0] = bilateral_gray3_pixel(top, center, bottom, 0, 0, width > 1, f->color, f->space, f->common);
        begin = 1;
    }
    const size_t interior = end < width ? end : last;
    for (size_t x = begin; x < interior; ++x) {
        output[x] = bilateral_gray3_pixel(top, center, bottom, x - 1, x, x + 1, f->color, f->space, f->common);
    }
    if (end == width && begin < end) {
        output[last] = bilateral_gray3_pixel(top, center, bottom, last - 1, last, last, f->color, f->space, f->common);
    }
}

static void bilateral_gray3(const filter_request_t *r, const esp_vision_libs_bilateral_config_t *config)
{
    float *color = (float *)fb_alloc(512 * sizeof(float), FB_ALLOC_NO_HINT) + 256;
    for (int value = 0; value < 256; ++value) {
        color[-value] = color[value] = bilateral_gaussian(value * (1.0f / 255), config->color_sigma);
    }
    const float diagonal = fast_sqrtf(2.0f), normalization = 1.0f / diagonal;
    const gray3_bilateral_t filter = {color, &config->common,
        {
            bilateral_gaussian(diagonal * normalization, config->space_sigma),
            bilateral_gaussian(normalization, config->space_sigma),
            color[0] * bilateral_gaussian(0, config->space_sigma)
        }
    };
    filter_gray3_rows(r, bilateral_gray3_row, &filter);
    fb_free();
}

static bool filter_gray3_direct(const filter_request_t *r, const esp_vision_libs_filter_config_t *common)
{
    if (r->op == FILTER_CONVOLVE) {
        const esp_vision_libs_convolve_config_t *c = r->config;
        return convolution_gray3(r, c->kernel, c->multiplier, c->add, common);
    }
    if (r->op == FILTER_BILATERAL) {
        bilateral_gray3(r, r->config);
        return true;
    }
    if (r->op == FILTER_GAUSSIAN) {
        const esp_vision_libs_gaussian_config_t *c = r->config;
        const int32_t kernel[] = {1, 2, 1, 2, c->unsharp ? -28 : 4, 2, 1, 2, 1};
        return convolution_gray3(r, kernel, c->multiplier / (c->unsharp ? -16.0f : 16.0f), c->add, common);
    }
    const esp_vision_libs_laplacian_config_t *c = r->config;
    const int32_t kernel[] = {-1, -2, -1, -2, c->sharpen ? 28 : 12, -2, -1, -2, -1};
    return convolution_gray3(r, kernel, c->multiplier / 16.0f, c->add, common);
}

static esp_vision_libs_status_t filter_execute(evl_imlib_scope_t *scope, void *argument)
{
    filter_request_t *r = argument;
    if (!evl_image_capacity(r->destination)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    const esp_vision_libs_filter_config_t *common = r->config;
    if (r->op >= FILTER_MEAN && r->op <= FILTER_BILATERAL) {
        size_t area;
        if (!evl_api_window(common->radius, &area) || area > INT32_MAX / 255 || common->offset < INT32_MIN + 255 || common->offset > INT32_MAX - 255) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    if (r->op >= FILTER_ERODE && r->op <= FILTER_BLACK_HAT) {
        size_t area;
        const esp_vision_libs_morphology_config_t *m = r->config;
        if (!evl_api_window(m->radius, &area) || area > INT_MAX) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    if (r->op == FILTER_BINARY) {
        const esp_vision_libs_binary_config_t *c = r->config;
        if (!evl_image_thresholds_valid(&c->thresholds, r->source->format)) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    if (r->op == FILTER_CONVOLVE) {
        const esp_vision_libs_convolve_config_t *c = r->config;
        if (!kernel_safe(c->kernel, c->kernel_count, c->multiplier, c->add)) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    esp_vision_libs_context_t context = evl_imlib_context(scope);
    const bool in_place = r->source->data == r->destination->data;
    const bool full_image = filter_full_image(r->source, r->roi);
    const bool row_filter = r->op == FILTER_CONVOLVE || r->op == FILTER_GAUSSIAN ||
                            r->op == FILTER_LAPLACIAN || r->op == FILTER_BILATERAL;
    const bool rows_safe = row_filter && r->source->format == ESP_VISION_LIBS_GRAY8 &&
                           !evl_context_overlaps(context, r->destination->data, r->destination->capacity_bytes) &&
                           !evl_context_overlaps(context, r->source->data, r->source->size_bytes) &&
                           (!r->mask || !evl_context_overlaps(context, r->mask->data, r->mask->size_bytes));
    if (rows_safe && common->radius == 1 && filter_gray3_direct(r, common)) {
        return ESP_VISION_LIBS_OK;
    }
    // Retain the packed in-place borrowing rules for general kernels.
    const bool direct = rows_safe && r->op != FILTER_GAUSSIAN && full_image && in_place && !r->mask &&
                        evl_image_is_packed(r->source);
    image_t image;
    if (direct) {
        image = (image_t) {
            .w = r->source->width, .h = r->source->height, .pixfmt = PIXFORMAT_GRAYSCALE, .data = r->destination->data,
        };
    } else {
        image = evl_image_stage(r->source);
    }
    image_t mask;
    image_t *mp = NULL;
    if (r->mask) {
        /* Native filters read the mask while modifying the staged source. */
        mask = evl_image_borrow_or_stage(context, r->mask);
        mp = &mask;
    }
    image_t output = image;
    if (r->destination->format != r->source->format) {
        output = (image_t) {
            .w = image.w, .h = image.h, .pixfmt = evl_image_pixformat(r->destination->format)
        };
        output.data = fb_alloc0(evl_image_row_bytes(output.w, r->destination->format) * output.h, FB_ALLOC_NO_HINT);
    }
    switch (r->op) {
    case FILTER_BINARY: {
        const esp_vision_libs_binary_config_t *c = r->config;
        list_t thresholds;
        evl_image_threshold_list(&c->thresholds, &thresholds);
        imlib_binary(&output, &image, &thresholds, c->thresholds.count && c->thresholds.invert, c->zero, mp);
        list_free(&thresholds);
        break;
    }
    case FILTER_HISTEQ:
        imlib_histeq(&image, mp);
        break;
    case FILTER_MEAN:
        imlib_mean_filter(&image, common->radius, common->threshold, common->offset, common->invert, mp);
        break;
    case FILTER_MEDIAN:
        imlib_median_filter(&image, common->radius, ((const esp_vision_libs_median_config_t *)r->config)->percentile, common->threshold, common->offset, common->invert, mp);
        break;
    case FILTER_MODE:
        imlib_mode_filter(&image, common->radius, common->threshold, common->offset, common->invert, mp);
        break;
    case FILTER_MIDPOINT:
        imlib_midpoint_filter(&image, common->radius, ((const esp_vision_libs_midpoint_config_t *)r->config)->bias, common->threshold, common->offset, common->invert, mp);
        break;
    case FILTER_CONVOLVE: {
        const esp_vision_libs_convolve_config_t *c = r->config;
        int *kernel = fb_alloc(c->kernel_count * sizeof(int), 0);
        for (size_t i = 0; i < c->kernel_count; ++i) {
            kernel[i] = c->kernel[i];
        }
        imlib_morph(&image, common->radius, kernel, c->multiplier, c->add, common->threshold, common->offset, common->invert, mp);
        break;
    }
    case FILTER_GAUSSIAN:
    case FILTER_LAPLACIAN: {
        const esp_vision_libs_gaussian_config_t *g = r->config;
        const esp_vision_libs_laplacian_config_t *l = r->config;
        size_t n = common->radius * 2 + 1, area = n * n;
        if (n > 31) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        int *pascal = fb_alloc(n * sizeof(int), 0), *kernel = fb_alloc(area * sizeof(int), 0);
        pascal[0] = 1;
        for (size_t i = 0; i + 1 < n; ++i) {
            int64_t value = (int64_t)pascal[i] * (n - 1 - i) / (i + 1);
            if (value > INT32_MAX) {
                return ESP_VISION_LIBS_INVALID_ARGUMENT;
            }
            pascal[i + 1] = value;
        }
        int64_t sum = 0;
        for (size_t y = 0; y < n; ++y) {
            for (size_t x = 0; x < n; ++x) {
                int64_t value = (int64_t)pascal[x] * pascal[y];
                if (value > INT32_MAX || sum > INT32_MAX - value) {
                    return ESP_VISION_LIBS_INVALID_ARGUMENT;
                }
                kernel[y * n + x] = r->op == FILTER_GAUSSIAN ? value : -value;
                sum += value;
            }
        }
        int64_t center = kernel[area / 2];
        if (r->op == FILTER_GAUSSIAN && g->unsharp) {
            center -= sum * 2;
            sum = -sum;
        }
        if (r->op == FILTER_LAPLACIAN) {
            center += sum * (l->sharpen ? 2 : 1);
        }
        if (center < INT32_MIN || center > INT32_MAX) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        kernel[area / 2] = center;
        float mul = (r->op == FILTER_GAUSSIAN ? g->multiplier : l->multiplier) / (sum ? sum : 1);
        float add = r->op == FILTER_GAUSSIAN ? g->add : l->add;
        uint64_t bound = 0;
        for (size_t i = 0; i < area; ++i) {
            bound += kernel[i] < 0 ? -(int64_t)kernel[i] : kernel[i];
        }
        if (bound > INT32_MAX / 255 || !isfinite(mul) || !isfinite(add) || fabs((double)mul) * bound * 255 + fabs((double)add) >= INT32_MAX) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        imlib_morph(&image, common->radius, kernel, mul, add, common->threshold, common->offset, common->invert, mp);
        break;
    }
    case FILTER_BILATERAL: {
        const esp_vision_libs_bilateral_config_t *c = r->config;
        imlib_bilateral_filter(&image, common->radius, c->color_sigma, c->space_sigma, common->threshold, common->offset, common->invert, mp);
        break;
    }
    case FILTER_ERODE:
    case FILTER_DILATE:
    case FILTER_OPEN:
    case FILTER_CLOSE:
    case FILTER_TOP_HAT:
    case FILTER_BLACK_HAT: {
        const esp_vision_libs_morphology_config_t *c = r->config;
        void (*const operations[])(image_t *, int, int, image_t *) = {imlib_erode, imlib_dilate, imlib_open, imlib_close, imlib_top_hat, imlib_black_hat};
        operations[r->op - FILTER_ERODE](&image, c->radius, c->threshold, mp);
        break;
    }
    case FILTER_EDGES: {
        const esp_vision_libs_edges_config_t *c = r->config;
        rectangle_t roi = evl_image_roi(r->source, r->roi);
        if (c->method == ESP_VISION_LIBS_EDGE_SIMPLE) {
            imlib_edge_simple(&image, &roi, c->low_threshold, c->high_threshold);
        } else {
            imlib_edge_canny(&image, &roi, c->low_threshold, c->high_threshold);
        }
        break;
    }
    }
    if (direct) {
        return ESP_VISION_LIBS_OK;
    }
    /* Only a separate destination with a partial commit needs the source
     * pixels outside its ROI. */
    if ((!in_place || r->destination->format != r->source->format) && !full_image && r->op != FILTER_EDGES) {
        for (uint32_t y = 0; y < r->source->height; ++y) {
            for (uint32_t x = 0; x < r->source->width; ++x) {
                uint32_t pixel = evl_image_read_native(r->source, x, y);
                if (r->destination->format != r->source->format) {
                    pixel = r->source->format == ESP_VISION_LIBS_RGB565_LE ? COLOR_RGB565_TO_BINARY(pixel) : pixel > 127;
                }
                evl_image_write_native(r->destination, x, y, pixel);
            }
        }
    }
    evl_image_commit(&output, r->destination, r->op == FILTER_EDGES ? NULL : r->roi);
    return ESP_VISION_LIBS_OK;
}
static bool filter_add_scratch(size_t *total, size_t payload)
{
    size_t bytes;
    if (!evl_native_scratch_bound(payload, &bytes) || bytes > SIZE_MAX - *total) {
        return false;
    }
    *total += bytes;
    return true;
}

esp_vision_libs_status_t evl_imlib_filter_workspace(
    esp_vision_libs_filter_workspace_kind_t kind, const esp_vision_libs_image_view_t *source,
    uint32_t radius, size_t kernel_area, const esp_vision_libs_image_view_t *mask, size_t *workspace_bytes)
{
    const bool gray8 = source->format == ESP_VISION_LIBS_GRAY8;
    const bool rgb565 = source->format == ESP_VISION_LIBS_RGB565_LE;
    const bool morphology = kind >= ESP_VISION_LIBS_FILTER_ERODE_DILATE;
    const bool order = kind >= ESP_VISION_LIBS_FILTER_MEDIAN && kind <= ESP_VISION_LIBS_FILTER_MIDPOINT;
    const size_t row = evl_image_row_bytes(source->width, source->format);
    if (radius == 1 && (morphology || order || (gray8 && kind == ESP_VISION_LIBS_FILTER_MEAN))) {
        size_t rows = 2;
        if (kind == ESP_VISION_LIBS_FILTER_OPEN_CLOSE || kind == ESP_VISION_LIBS_FILTER_HAT) {
            rows = kind == ESP_VISION_LIBS_FILTER_HAT && source->format != ESP_VISION_LIBS_GRAY1 ? 4 : 3;
        }
        // The order-filter shortcuts for RGB565 do not cover the packed row kernel.
        if (morphology || !rgb565) {
            *workspace_bytes = row * rows;
            return ESP_VISION_LIBS_OK;
        }
    }

    size_t total = 0;
    const bool gray3_bilateral = gray8 && radius == 1 && kind == ESP_VISION_LIBS_FILTER_BILATERAL;
    const bool borrow = gray8 && !mask && evl_image_is_packed(source) &&
                        (kind == ESP_VISION_LIBS_FILTER_CONVOLVE || kind == ESP_VISION_LIBS_FILTER_LAPLACIAN ||
                         kind == ESP_VISION_LIBS_FILTER_BILATERAL);
    if ((!gray3_bilateral && !borrow && !filter_add_scratch(&total, row * source->height)) ||
            (!gray3_bilateral && mask && !evl_image_is_packed(mask) &&
             !filter_add_scratch(&total, evl_image_row_bytes(mask->width, mask->format) * mask->height))) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }

    if (kind == ESP_VISION_LIBS_FILTER_HISTEQ) {
        if (!filter_add_scratch(&total, 256 * sizeof(uint32_t))) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        *workspace_bytes = total;
        return ESP_VISION_LIBS_OK;
    }

    if (!filter_add_scratch(&total, row * ((size_t)radius + 1))) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    switch (kind) {
    case ESP_VISION_LIBS_FILTER_MEDIAN:
    case ESP_VISION_LIBS_FILTER_MODE:
        if ((gray8 && !filter_add_scratch(&total, kind == ESP_VISION_LIBS_FILTER_MODE ? 256 : 64)) ||
                (rgb565 && (!filter_add_scratch(&total, 32) || !filter_add_scratch(&total, 64) ||
                            !filter_add_scratch(&total, 32)))) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        break;
    case ESP_VISION_LIBS_FILTER_MIDPOINT:
        if (!filter_add_scratch(&total, 256)) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        break;
    case ESP_VISION_LIBS_FILTER_GAUSSIAN:
    case ESP_VISION_LIBS_FILTER_LAPLACIAN:
        if (!filter_add_scratch(&total, (radius * 2 + 1) * sizeof(int))) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
    // Fall through: generated and caller-supplied kernels both need coefficient storage.
    /* fall through */
    case ESP_VISION_LIBS_FILTER_CONVOLVE:
        if (!filter_add_scratch(&total, kernel_area * sizeof(int))) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        break;
    case ESP_VISION_LIBS_FILTER_BILATERAL:
        if (!filter_add_scratch(&total, (gray8 ? 512 : rgb565 ? 64 : 4) * sizeof(float)) ||
                (rgb565 && !filter_add_scratch(&total, 128 * sizeof(float))) ||
                (!gray3_bilateral && !filter_add_scratch(&total, kernel_area * sizeof(float)))) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        break;
    case ESP_VISION_LIBS_FILTER_HAT:
        if (!filter_add_scratch(&total, row * source->height) || !filter_add_scratch(&total, row) ||
                !filter_add_scratch(&total, row)) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        break;
    default:
        break;
    }
    *workspace_bytes = total;
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t evl_image_backend_filter_run(esp_vision_libs_context_t context, filter_op_t op,
                                                      const esp_vision_libs_image_view_t *source, const esp_vision_libs_rect_t *roi, const void *config, size_t config_size,
                                                      esp_vision_libs_image_buffer_t *destination)
{
    const esp_vision_libs_image_view_t *mask = filter_mask(op, config);
    if (source->width != destination->width || source->height != destination->height ||
            (source->format != destination->format && !(op == FILTER_BINARY && destination->format == ESP_VISION_LIBS_GRAY1))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_image_pair(source, roi, destination, config, config_size, mask, true);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (op == FILTER_BINARY) {
        const esp_vision_libs_binary_config_t *c = config;
        if (evl_image_readonly_alias(destination, c->thresholds.items, c->thresholds.count * sizeof(*c->thresholds.items))) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    if (op == FILTER_CONVOLVE) {
        const esp_vision_libs_convolve_config_t *c = config;
        if (evl_image_readonly_alias(destination, c->kernel, c->kernel_count * sizeof(*c->kernel))) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    if (source->format > ESP_VISION_LIBS_RGB565_LE || (op == FILTER_HISTEQ && (source->format == ESP_VISION_LIBS_GRAY1 || ((const esp_vision_libs_histeq_config_t *)config)->adaptive)) ||
            (op == FILTER_EDGES && source->format != ESP_VISION_LIBS_GRAY8)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    filter_request_t request = {op, source, mask, roi, config, destination};
    return evl_native_execute(context, filter_execute, &request);
}
