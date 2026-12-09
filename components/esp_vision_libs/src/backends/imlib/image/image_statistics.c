/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"
#include "evl_image_internal.h"
#include <limits.h>

/* Thresholded statistics count each matching predicate separately. Bound the
 * worst-case sample count before the backend's signed-int counters can wrap;
 * this also keeps native regression's int64 coordinate moments representable. */
static bool threshold_samples_fit(const esp_vision_libs_image_view_t *image,
                                  const esp_vision_libs_rect_t *roi,
                                  const esp_vision_libs_thresholds_t *thresholds,
                                  uint32_t x_stride, uint32_t y_stride)
{
    size_t width = roi ? (size_t)roi->width : image->width;
    size_t height = roi ? (size_t)roi->height : image->height;
    size_t samples = ((width - 1) / x_stride + 1) * ((height - 1) / y_stride + 1);
    return thresholds->count <= (size_t)INT_MAX / samples;
}

static pixformat_t histogram_format(esp_vision_libs_channels_t channels)
{
    return channels == ESP_VISION_LIBS_CHANNEL_BINARY ? PIXFORMAT_BINARY : channels == ESP_VISION_LIBS_CHANNEL_GRAY ? PIXFORMAT_GRAYSCALE : PIXFORMAT_RGB565;
}
static bool histogram_native(const esp_vision_libs_histogram_view_t *view, histogram_t *native)
{
    for (size_t c = 0; c < 3; c++) {
        if (view->bin_count[c] > INT_MAX) {
            return false;
        }
        float sum = 0;
        for (size_t i = 0; i < view->bin_count[c]; i++) {
            float p = view->bins[c][i];
            if (!isfinite(p) || p < 0 || p > 1) {
                return false;
            }
            sum += p;
        }
        if (!isfinite(sum) || (sum != 0 && fabsf(sum - 1.0f) > 0.001f)) {
            return false;
        }
    }
    *native = (histogram_t) {
        .LBinCount = (int)view->bin_count[0], .LBins = (float *)view->bins[0], .ABinCount = (int)view->bin_count[1], .ABins = (float *)view->bins[1], .BBinCount = (int)view->bin_count[2], .BBins = (float *)view->bins[2]
    };
    return true;
}
static void statistics_export(const statistics_t *n, esp_vision_libs_channels_t channels, esp_vision_libs_statistics_t *out)
{
    memset(out, 0, sizeof(*out));
    out->channels = channels;
#define EVL_CHANNEL(C,N) out->values[C]=(esp_vision_libs_channel_statistics_t){n->N##Mean,n->N##Median,n->N##Mode,n->N##STDev,n->N##Min,n->N##Max,n->N##LQ,n->N##UQ}
    EVL_CHANNEL(0, L);
    if (channels == ESP_VISION_LIBS_CHANNEL_LAB) {
        EVL_CHANNEL(1, A);
        EVL_CHANNEL(2, B);
    }
#undef EVL_CHANNEL
}
esp_vision_libs_status_t evl_image_backend_histogram_statistics(const esp_vision_libs_histogram_view_t *view, esp_vision_libs_statistics_t *out)
{
    histogram_t h;
    if (!histogram_native(view, &h)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    statistics_t n;
    imlib_get_statistics(&n, histogram_format(view->channels), &h);
    esp_vision_libs_statistics_t staged;
    statistics_export(&n, view->channels, &staged);
    *out = staged;
    return ESP_VISION_LIBS_OK;
}
esp_vision_libs_status_t evl_image_backend_histogram_values(const esp_vision_libs_histogram_view_t *view, float p, bool threshold, esp_vision_libs_channel_values_t *out)
{
    histogram_t h;
    if (!histogram_native(view, &h)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_channel_values_t staged = {.channels = view->channels};
    if (threshold) {
        threshold_t n;
        imlib_get_threshold(&n, histogram_format(view->channels), &h);
        staged.values[0] = n.LValue;
        staged.values[1] = n.AValue;
        staged.values[2] = n.BValue;
    } else {
        percentile_t n;
        imlib_get_percentile(&n, histogram_format(view->channels), &h, p);
        staged.values[0] = n.LValue;
        staged.values[1] = n.AValue;
        staged.values[2] = n.BValue;
    }
    *out = staged;
    return ESP_VISION_LIBS_OK;
}
typedef struct {
    const esp_vision_libs_image_view_t *image;
    const esp_vision_libs_rect_t *roi;
    const esp_vision_libs_histogram_config_t *config;
    esp_vision_libs_histogram_buffer_t *histogram;
    esp_vision_libs_statistics_t *statistics;
    void *output_descriptor;
    size_t output_size;
    bool started;
} statistics_args_t;

static bool gray8_bounded_bins(const esp_vision_libs_image_view_t *image, const esp_vision_libs_histogram_config_t *config)
{
    return image->format == ESP_VISION_LIBS_GRAY8 && config->bin_count[0] <= 256;
}

typedef union {
    uint32_t count[256];
    float frequency[256];
} gray8_bins_t;

static void gray8_histogram(const statistics_args_t *args, gray8_bins_t *bins)
{
    const esp_vision_libs_thresholds_t *thresholds = &args->config->thresholds;
    const int bin_count = (int)args->config->bin_count[0];
    const float multiplier = (bin_count - 1) / 255.0f;
    evl_image_gray8_counts(args->image, args->roi, args->config->difference, bins->count);
    uint32_t total = 0;
    for (int pixel = 0; pixel < 256; ++pixel) {
        uint32_t occurrences = bins->count[pixel];
        if (!occurrences) {
            continue;
        }
        if (thresholds->count) {
            uint32_t matches = 0;
            for (size_t i = 0; i < thresholds->count; ++i) {
                const esp_vision_libs_threshold_t *t = &thresholds->items[i];
                matches += ((t->low[0] <= pixel && pixel <= t->high[0]) ^ thresholds->invert);
            }
            // Preserve the contribution of each threshold, even if they overlap.
            occurrences *= matches;
        }
        total += occurrences;
        /* Fold in ascending pixel order. The original bin multiplier is
         * at most one, so the bucket never overwrites a future pixel count. */
        const int bucket = bin_count == 256 ? pixel : fast_roundf(pixel * multiplier);
        bins->count[pixel] = 0;
        bins->count[bucket] += occurrences;
    }
    const float scale = total ? 1 / (float)total : 0;
    for (int i = 0; i < bin_count; ++i) {
        bins->frequency[i] = bins->count[i] * scale;
    }
}

enum {
    LAB_L_BINS = COLOR_L_MAX - COLOR_L_MIN + 1,
    LAB_A_BINS = COLOR_A_MAX - COLOR_A_MIN + 1,
    LAB_B_BINS = COLOR_B_MAX - COLOR_B_MIN + 1,
};

typedef union {
    struct {
        uint32_t l[LAB_L_BINS], a[LAB_A_BINS], b[LAB_B_BINS];
    } counts;
    struct {
        float l[LAB_L_BINS], a[LAB_A_BINS], b[LAB_B_BINS];
    } frequencies;
} lab_bins_t;

static bool rgb565_bounded_bins(const esp_vision_libs_image_view_t *image, const esp_vision_libs_histogram_config_t *config)
{
    return image->format == ESP_VISION_LIBS_RGB565_LE &&
           config->bin_count[0] <= LAB_L_BINS && config->bin_count[1] <= LAB_A_BINS && config->bin_count[2] <= LAB_B_BINS;
}

static bool rgb565_default_bins(const esp_vision_libs_histogram_config_t *config)
{
    return !config->thresholds.count && !config->difference &&
           config->bin_count[0] == LAB_L_BINS && config->bin_count[1] == LAB_A_BINS && config->bin_count[2] == LAB_B_BINS;
}

static void rgb565_default_histogram(const statistics_args_t *args, lab_bins_t *bins)
{
    const esp_vision_libs_image_view_t *image = args->image;
    const size_t x = args->roi ? (size_t)args->roi->x : 0;
    const size_t y = args->roi ? (size_t)args->roi->y : 0;
    const size_t width = args->roi ? (size_t)args->roi->width : image->width;
    const size_t height = args->roi ? (size_t)args->roi->height : image->height;
    const uint8_t *base = (const uint8_t *)image->data + x * 2;
    memset(bins, 0, sizeof(*bins));

    // With one bin per LAB value, the original bin multiplier is exactly one.
    for (size_t row = y; row < y + height; ++row) {
        const uint8_t *pixels = base + row * image->stride_bytes;
        for (size_t col = 0; col < width; ++col, pixels += 2) {
            const unsigned pixel = pixels[0] | ((unsigned)pixels[1] << 8);
            ++bins->counts.l[COLOR_RGB565_TO_L(pixel) - COLOR_L_MIN];
            ++bins->counts.a[COLOR_RGB565_TO_A(pixel) - COLOR_A_MIN];
            ++bins->counts.b[COLOR_RGB565_TO_B(pixel) - COLOR_B_MIN];
        }
        evl_native_poll();
    }

    const float scale = 1 / (float)(width * height);
    for (size_t i = 0; i < LAB_L_BINS; ++i) {
        bins->frequencies.l[i] = bins->counts.l[i] * scale;
    }
    for (size_t i = 0; i < LAB_A_BINS; ++i) {
        bins->frequencies.a[i] = bins->counts.a[i] * scale;
    }
    for (size_t i = 0; i < LAB_B_BINS; ++i) {
        bins->frequencies.b[i] = bins->counts.b[i] * scale;
    }
}

static unsigned rgb565_read(const uint8_t *pixel)
{
    return pixel[0] | ((unsigned)pixel[1] << 8);
}

static unsigned rgb565_difference(unsigned pixel, unsigned other)
{
    const int r = abs((int)COLOR_RGB565_TO_R5(pixel) - (int)COLOR_RGB565_TO_R5(other));
    const int g = abs((int)COLOR_RGB565_TO_G6(pixel) - (int)COLOR_RGB565_TO_G6(other));
    const int b = abs((int)COLOR_RGB565_TO_B5(pixel) - (int)COLOR_RGB565_TO_B5(other));
    return COLOR_R5_G6_B5_TO_RGB565(r, g, b);
}

static void lab_histogram_buckets(uint32_t *counts, float *frequencies,
                                  size_t native_count, size_t bin_count, float scale)
{
    if (bin_count < native_count) {
        const float multiplier = (bin_count - 1) / (float)(native_count - 1);
        // Each mapped index is at or below the current value, so it cannot clobber a future count.
        for (size_t value = 0; value < native_count; ++value) {
            const uint32_t occurrences = counts[value];
            counts[value] = 0;
            counts[fast_roundf(value * multiplier)] += occurrences;
        }
    }
    for (size_t i = 0; i < bin_count; ++i) {
        frequencies[i] = counts[i] * scale;
    }
}

static void rgb565_histogram(const statistics_args_t *args, lab_bins_t *bins)
{
    const esp_vision_libs_image_view_t *image = args->image;
    const size_t x = args->roi ? (size_t)args->roi->x : 0;
    const size_t y = args->roi ? (size_t)args->roi->y : 0;
    const size_t width = args->roi ? (size_t)args->roi->width : image->width;
    const size_t height = args->roi ? (size_t)args->roi->height : image->height;
    const uint8_t *base = (const uint8_t *)image->data + x * 2;
    const esp_vision_libs_image_view_t *difference = args->config->difference;
    const esp_vision_libs_thresholds_t *thresholds = &args->config->thresholds;
    uint32_t total = thresholds->count ? 0 : width * height;
    memset(bins, 0, sizeof(*bins));

    for (size_t row = y; row < y + height; ++row) {
        const uint8_t *pixels = base + row * image->stride_bytes;
        const uint8_t *other = difference ?
                               (const uint8_t *)difference->data + row * difference->stride_bytes + x * 2 : NULL;
        for (size_t col = 0; col < width; ++col) {
            unsigned pixel = rgb565_read(pixels + col * 2);
            if (other) {
                pixel = rgb565_difference(pixel, rgb565_read(other + col * 2));
            }
            const int l = COLOR_RGB565_TO_L(pixel), a = COLOR_RGB565_TO_A(pixel), b = COLOR_RGB565_TO_B(pixel);
            uint32_t weight = !thresholds->count;
            for (size_t i = 0; i < thresholds->count; ++i) {
                const esp_vision_libs_threshold_t *t = &thresholds->items[i];
                weight += ((t->low[0] <= l && l <= t->high[0] &&
                            t->low[1] <= a && a <= t->high[1] &&
                            t->low[2] <= b && b <= t->high[2]) ^ thresholds->invert);
            }
            bins->counts.l[l - COLOR_L_MIN] += weight;
            bins->counts.a[a - COLOR_A_MIN] += weight;
            bins->counts.b[b - COLOR_B_MIN] += weight;
            if (thresholds->count) {
                total += weight;
            }
        }
        evl_native_poll();
    }

    const float scale = total ? 1 / (float)total : 0;
    lab_histogram_buckets(bins->counts.l, bins->frequencies.l, LAB_L_BINS, args->config->bin_count[0], scale);
    lab_histogram_buckets(bins->counts.a, bins->frequencies.a, LAB_A_BINS, args->config->bin_count[1], scale);
    lab_histogram_buckets(bins->counts.b, bins->frequencies.b, LAB_B_BINS, args->config->bin_count[2], scale);
}

static esp_vision_libs_status_t statistics_execute(evl_imlib_scope_t *scope, void *opaque)
{
    statistics_args_t *a = opaque;
    const esp_vision_libs_histogram_config_t *c = a->config;
    esp_vision_libs_context_t context = evl_imlib_context(scope);
    if (evl_context_overlaps(context, a->output_descriptor, a->output_size)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (a->histogram) {
        for (size_t i = 0; i < 3; ++i) {
            if (evl_context_overlaps(context, a->histogram->bins[i].items,
                                     a->histogram->bins[i].capacity * sizeof(float))) {
                return ESP_VISION_LIBS_INVALID_ARGUMENT;
            }
            a->histogram->bins[i].count = 0;
            a->histogram->bins[i].required_count = 0;
            a->histogram->bin_count[i] = 0;
        }
    }
    a->started = true;
    if (a->histogram) {
        bool small = false;
        for (size_t i = 0; i < 3; i++) {
            a->histogram->bin_count[i] = c->bin_count[i];
            a->histogram->bins[i].required_count = c->bin_count[i];
            small |= a->histogram->bins[i].capacity < c->bin_count[i];
        }
        if (small) {
            return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
        }
    }
    histogram_t h = {0};
    float **bins[3] = {&h.LBins, &h.ABins, &h.BBins};
    int *counts[3] = {&h.LBinCount, &h.ABinCount, &h.BBinCount};
    pixformat_t format = evl_image_pixformat(a->image->format);
    const evl_pool_t pool = evl_workspace_reserved(context, EVL_POOL_PSRAM) ? EVL_POOL_PSRAM : EVL_POOL_INTERNAL;
    size_t gray_workspace, lab_workspace;
    if (gray8_bounded_bins(a->image, c) &&
            evl_native_scratch_bound(sizeof(gray8_bins_t), &gray_workspace) &&
            evl_workspace_available(context, pool, 1) >= gray_workspace &&
            !evl_context_overlaps(context, a->image->data, a->image->size_bytes) &&
            (!c->difference || !evl_context_overlaps(context, c->difference->data, c->difference->size_bytes))) {
        gray8_bins_t *gray = fb_alloc(sizeof(*gray), FB_ALLOC_NO_HINT);
        gray8_histogram(a, gray);
        h.LBinCount = (int)c->bin_count[0];
        h.LBins = gray->frequency;
    } else if (rgb565_bounded_bins(a->image, c) &&
               evl_native_scratch_bound(sizeof(lab_bins_t), &lab_workspace) &&
               evl_workspace_available(context, pool, 1) >= lab_workspace &&
               !evl_context_overlaps(context, a->image->data, a->image->size_bytes) &&
               !evl_context_overlaps(context, c->thresholds.items, c->thresholds.count * sizeof(*c->thresholds.items)) &&
               (!c->difference || !evl_context_overlaps(context, c->difference->data, c->difference->size_bytes))) {
        lab_bins_t *lab = fb_alloc(sizeof(*lab), FB_ALLOC_NO_HINT);
        if (rgb565_default_bins(c)) {
            rgb565_default_histogram(a, lab);
        } else {
            rgb565_histogram(a, lab);
        }
        h = (histogram_t) {
            .LBinCount = (int)c->bin_count[0], .LBins = lab->frequencies.l,
            .ABinCount = (int)c->bin_count[1], .ABins = lab->frequencies.a,
            .BBinCount = (int)c->bin_count[2], .BBins = lab->frequencies.b,
        };
    } else {
        for (size_t i = 0; i < 3; ++i) {
            if (c->bin_count[i]) {
                *counts[i] = (int)c->bin_count[i];
                *bins[i] = fb_alloc(c->bin_count[i] * sizeof(float), FB_ALLOC_NO_HINT);
            }
        }
        /* Histogram reads both images without modifying either. */
        image_t image = evl_image_borrow_or_stage(context, a->image), other = {0};
        if (c->difference) {
            other = evl_image_borrow_or_stage(context, c->difference);
        }
        rectangle_t roi = evl_image_roi(a->image, a->roi);
        list_t thresholds;
        evl_image_threshold_list(&c->thresholds, &thresholds);
        imlib_get_histogram(&h, &image, &roi, &thresholds, c->thresholds.invert, c->difference ? &other : NULL);
        list_free(&thresholds);
    }
    esp_vision_libs_channels_t channels = a->image->format == ESP_VISION_LIBS_GRAY1 ? ESP_VISION_LIBS_CHANNEL_BINARY : a->image->format == ESP_VISION_LIBS_GRAY8 ? ESP_VISION_LIBS_CHANNEL_GRAY : ESP_VISION_LIBS_CHANNEL_LAB;
    if (a->histogram) {
        a->histogram->channels = channels;
        for (size_t i = 0; i < 3; i++) {
            if (c->bin_count[i]) {
                memcpy(a->histogram->bins[i].items, *bins[i], c->bin_count[i]*sizeof(float));
            }
            a->histogram->bins[i].count = c->bin_count[i];
        }
    }
    if (a->statistics) {
        statistics_t stats;
        imlib_get_statistics(&stats, format, &h);
        statistics_export(&stats, channels, a->statistics);
    }
    return ESP_VISION_LIBS_OK;
}
static bool statistics_overlap(const void *p, size_t n, const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi, const esp_vision_libs_histogram_config_t *c)
{
    return evl_api_overlap(p, n, image, sizeof(*image)) || evl_api_overlap(p, n, image->data, image->size_bytes) || evl_api_overlap(p, n, roi, roi ? sizeof(*roi) : 0) || evl_api_overlap(p, n, c, sizeof(*c)) || evl_api_overlap(p, n, c->thresholds.items, c->thresholds.count * sizeof(*c->thresholds.items)) || (c->difference && (evl_api_overlap(p, n, c->difference, sizeof(*c->difference)) || evl_api_overlap(p, n, c->difference->data, c->difference->size_bytes)));
}
static bool statistics_fallback_workspace(const esp_vision_libs_image_view_t *image,
                                          const esp_vision_libs_histogram_config_t *config, size_t *out)
{
    size_t workspace = 0;
    for (size_t i = 0; i < 3; ++i) {
        if (!config->bin_count[i]) {
            continue;
        }
        size_t bytes;
        if (!evl_native_scratch_bound(config->bin_count[i] * sizeof(float), &bytes) ||
                bytes > SIZE_MAX - workspace) {
            return false;
        }
        workspace += bytes;
    }
    const esp_vision_libs_image_view_t *views[] = {image, config->difference};
    for (size_t i = 0; i < 2; ++i) {
        const esp_vision_libs_image_view_t *view = views[i];
        if (view && !evl_image_is_packed(view)) {
            size_t bytes;
            if (!evl_native_scratch_bound(evl_image_row_bytes(view->width, view->format) * view->height, &bytes) ||
                    bytes > SIZE_MAX - workspace) {
                return false;
            }
            workspace += bytes;
        }
    }
    *out = workspace;
    return true;
}

esp_vision_libs_status_t evl_imlib_histogram_workspace(const esp_vision_libs_image_view_t *image,
                                                       const esp_vision_libs_histogram_config_t *config,
                                                       size_t *workspace_bytes)
{
    const size_t payload = gray8_bounded_bins(image, config) ? sizeof(gray8_bins_t) :
                           rgb565_bounded_bins(image, config) ? sizeof(lab_bins_t) : 0;
    const bool sized = payload ? evl_native_scratch_bound(payload, workspace_bytes) :
                       statistics_fallback_workspace(image, config, workspace_bytes);
    return sized ? ESP_VISION_LIBS_OK : ESP_VISION_LIBS_NO_MEMORY;
}

esp_vision_libs_status_t evl_image_backend_statistics_run(esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi, const esp_vision_libs_histogram_config_t *config, esp_vision_libs_histogram_buffer_t *histogram, esp_vision_libs_statistics_t *statistics)
{
    if (image->format > ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    for (size_t i = 0; i < 3; i++) {
        if (histogram && statistics_overlap(histogram->bins[i].items, histogram->bins[i].capacity * sizeof(float), image, roi, config)) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    if (!threshold_samples_fit(image, roi, &config->thresholds, 1, 1) ||
            !evl_image_thresholds_valid(&config->thresholds, image->format)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_histogram_buffer_t staged_histogram = {0};
    esp_vision_libs_statistics_t staged_statistics = {0};
    if (histogram) {
        staged_histogram = *histogram;
    }
    statistics_args_t args = {.image = image, .roi = roi, .config = config,
                              .histogram = histogram ? &staged_histogram : NULL,
                              .statistics = statistics ? &staged_statistics : NULL,
                              .output_descriptor = histogram ? (void *)histogram : (void *)statistics,
                              .output_size = histogram ? sizeof(*histogram) : sizeof(*statistics)
                             };
    const bool bounded_gray = gray8_bounded_bins(image, config);
    const bool bounded_lab = rgb565_bounded_bins(image, config);
    esp_vision_libs_status_t status = ESP_VISION_LIBS_NO_MEMORY;
    if (context) {
        status = evl_native_execute(context, statistics_execute, &args);
    } else if (bounded_gray || bounded_lab) {
        const size_t payload = bounded_gray ? sizeof(gray8_bins_t) : sizeof(lab_bins_t);
        size_t workspace;
        if (evl_native_scratch_bound(payload, &workspace)) {
            status = evl_native_execute_temporary(workspace, true, statistics_execute, &args);
        }
    }
    const bool retry_small = status == ESP_VISION_LIBS_NO_MEMORY &&
                             ((bounded_gray && config->bin_count[0] < 256) ||
                              (bounded_lab && (config->bin_count[0] < LAB_L_BINS ||
                                               config->bin_count[1] < LAB_A_BINS ||
                                               config->bin_count[2] < LAB_B_BINS)));
    if (!context && ((!bounded_gray && !bounded_lab) || retry_small)) {
        // A small custom histogram can use fewer counters in the fallback.
        size_t workspace;
        if (!statistics_fallback_workspace(image, config, &workspace)) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        status = evl_native_execute_temporary(workspace, workspace <= 4096, statistics_execute, &args);
    }
    if (status == ESP_VISION_LIBS_OK) {
        if (histogram) {
            *histogram = staged_histogram;
        } else {
            *statistics = staged_statistics;
        }
    } else if (histogram && args.started) {
        for (size_t i = 0; i < 3; ++i) {
            histogram->bins[i].count = 0;
            histogram->bin_count[i] = 0;
            histogram->bins[i].required_count = status == ESP_VISION_LIBS_BUFFER_TOO_SMALL ?
                                                staged_histogram.bins[i].required_count : 0;
        }
    }
    return status;
}

typedef struct {
    const esp_vision_libs_image_view_t *image;
    const esp_vision_libs_rect_t *roi;
    const esp_vision_libs_regression_config_t *config;
    esp_vision_libs_regression_result_t *out;
    esp_vision_libs_regression_result_t *output_descriptor;
} regression_args_t;

static esp_vision_libs_status_t regression_execute(evl_imlib_scope_t *scope, void *opaque)
{
    const regression_args_t *args = opaque;
    const esp_vision_libs_regression_config_t *config = args->config;
    if (evl_context_overlaps(evl_imlib_context(scope), args->output_descriptor, sizeof(*args->output_descriptor))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    // The robust estimator uses all remaining workspace to sample points.
    // Keep its available capacity and sampling behavior identical.
    image_t image = config->robust ? evl_image_stage(args->image) :
                    evl_image_borrow_or_stage(evl_imlib_context(scope), args->image);
    rectangle_t roi = evl_image_roi(args->image, args->roi);
    list_t thresholds;
    evl_image_threshold_list(&config->thresholds, &thresholds);
    find_lines_list_lnk_data_t line = {0};
    args->out->valid = imlib_get_regression(&line, &image, &roi,
                                            IM_MIN(config->x_stride, 32768U), IM_MIN(config->y_stride, 32768U),
                                            &thresholds, config->thresholds.invert, config->area_threshold,
                                            config->pixels_threshold, config->robust);
    if (args->out->valid) {
        args->out->line = evl_image_export_line(&line);
    }
    list_free(&thresholds);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t evl_image_backend_regression_run(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_regression_config_t *config,
    esp_vision_libs_regression_result_t *out)
{
    if (!threshold_samples_fit(image, roi, &config->thresholds, config->x_stride, config->y_stride) ||
            !evl_image_thresholds_valid(&config->thresholds, image->format)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_regression_result_t staged = {0};
    regression_args_t args = {image, roi, config, &staged, out};
    esp_vision_libs_status_t status = evl_native_execute(context, regression_execute, &args);
    if (status == ESP_VISION_LIBS_OK) {
        *out = staged;
    }
    return status;
}
