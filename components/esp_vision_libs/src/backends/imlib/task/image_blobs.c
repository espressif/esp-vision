/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright (C) 2013-2024 OpenMV, LLC.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 * Blob value geometry adapted from the Image Python module.
 * Native caller-owned result and callback adaptation: Espressif Systems, 2026.
 */
#include "image_features_backend.h"
#include "evl_image_internal.h"
#include <limits.h>

static float blob_point_distance(esp_vision_libs_point_t a, esp_vision_libs_point_t b)
{
    float x = a.x - b.x, y = a.y - b.y;
    return fast_sqrtf(x * x + y * y);
}
static float safe_div(float a, float b)
{
    return b ? a / b : 0;
}
static void export_blob(const find_blobs_list_lnk_data_t *n, esp_vision_libs_blob_t *o, uint32_t *histograms, size_t offset)
{
    *o = (esp_vision_libs_blob_t) {
        .box = {n->rect.x, n->rect.y, n->rect.w, n->rect.h}, .pixels = n->pixels, .perimeter = n->perimeter, .threshold_code = n->code, .merged_count = n->count, .centroid_x = n->centroid_x, .centroid_y = n->centroid_y, .rotation_radians = n->rotation, .roundness = n->roundness, .elongation = 1 - n->roundness, .density = safe_div(n->pixels, (float)n->rect.w * n->rect.h), .compactness = safe_div(n->pixels * 4.0f * IMLIB_PI, (float)n->perimeter * n->perimeter)
    };
    point_t corners[4];
    point_min_area_rectangle((point_t *)n->corners, corners, FIND_BLOBS_CORNERS_RESOLUTION);
    esp_vision_libs_point_t mids[4], center = {0};
    float area = 0, perimeter = 0;
    for (int i = 0; i < 4; i++) {
        o->corners[i] = (esp_vision_libs_point_t) {
            n->corners[i * 5].x, n->corners[i * 5].y
        };
        o->min_corners[i] = (esp_vision_libs_point_t) {
            corners[i].x, corners[i].y
        };
        center.x += corners[i].x;
        center.y += corners[i].y;
    }
    center.x /= 4;
    center.y /= 4;
    float radius = 0;
    for (int i = 0; i < 4; i++) {
        esp_vision_libs_point_t p = o->min_corners[i], q = o->min_corners[(i + 1) % 4];
        mids[i] = (esp_vision_libs_point_t) {
            (p.x + q.x) / 2, (p.y + q.y) / 2
        };
        area += (float)p.x * q.y - (float)p.y * q.x;
        perimeter += blob_point_distance(p, q);
        radius = IM_MAX(radius, blob_point_distance(p, center));
    }
    o->solidity = IM_MIN(safe_div(n->pixels, area / 2), 1);
    o->convexity = IM_MIN(safe_div(perimeter, n->perimeter), 1);
    float l0 = blob_point_distance(mids[0], mids[2]), l1 = blob_point_distance(mids[1], mids[3]);
    esp_vision_libs_segment_t axis0 = {mids[0], mids[2]}, axis1 = {mids[1], mids[3]};
    o->major_axis = l0 >= l1 ? axis0 : axis1;
    o->minor_axis = l0 < l1 ? axis0 : axis1;
    o->enclosing_circle = (esp_vision_libs_circle_geometry_t) {
        center.x, center.y, fast_roundf(radius)
    };
    float rotation = l0 >= l1 ? IM_RAD2DEG(fast_atan2f(mids[0].y - mids[2].y, mids[0].x - mids[2].x)) : IM_RAD2DEG(fast_atan2f(mids[1].y - mids[3].y, mids[1].x - mids[3].x) + IMLIB_PI_2);
    o->enclosed_ellipse = (esp_vision_libs_ellipse_geometry_t) {
        center.x, center.y, (int)IM_MIN(blob_point_distance(mids[0], center), blob_point_distance(mids[2], center)), (int)IM_MIN(blob_point_distance(mids[1], center), blob_point_distance(mids[3], center)), (int)rotation
    };
    o->x_histogram = (esp_vision_libs_range_t) {
        offset, n->x_hist_bins_count
    };
    o->y_histogram = (esp_vision_libs_range_t) {
        offset + n->x_hist_bins_count, n->y_hist_bins_count
    };
    for (size_t i = 0; i < n->x_hist_bins_count; i++) {
        histograms[offset + i] = n->x_hist_bins[i];
    }
    for (size_t i = 0; i < n->y_hist_bins_count; i++) {
        histograms[offset + n->x_hist_bins_count + i] = n->y_hist_bins[i];
    }
}
typedef struct {
    const esp_vision_libs_image_view_t *image;
    const esp_vision_libs_rect_t *roi;
    const esp_vision_libs_blobs_config_t *config;
    const esp_vision_libs_blob_callbacks_t *callbacks;
    esp_vision_libs_blob_buffer_t *out;
    esp_vision_libs_u32_buffer_t *histograms;
    esp_vision_libs_blob_result_fn result;
    void *user;
    bool started;
} blobs_args_t;
static bool blob_filter(void *opaque, find_blobs_list_lnk_data_t *blob)
{
    blobs_args_t *a = opaque;
    esp_vision_libs_blob_t value;
    size_t count = (size_t)blob->x_hist_bins_count + blob->y_hist_bins_count;
    uint32_t *bins = count ? m_malloc(count * sizeof(*bins)) : NULL;
    export_blob(blob, &value, bins, 0);
    esp_vision_libs_blob_view_t view = {&value, bins, count};
    bool accept = false;
    void *state = a->result ? evl_native_pause() : NULL;
    esp_vision_libs_status_t status = a->callbacks->filter(a->callbacks->user, &view, &accept);
    if (state) {
        evl_native_resume(state);
    }
    if (bins) {
        m_free(bins);
    }
    if (status != ESP_VISION_LIBS_OK) {
        evl_native_fail(ESP_VISION_LIBS_CALLBACK_ERROR);
    }
    return accept;
}
static bool blob_merge(void *opaque, find_blobs_list_lnk_data_t *left, find_blobs_list_lnk_data_t *right)
{
    blobs_args_t *a = opaque;
    esp_vision_libs_blob_t values[2];
    find_blobs_list_lnk_data_t *input[2] = {left, right};
    esp_vision_libs_blob_view_t views[2];
    uint32_t *bins[2];
    for (int i = 0; i < 2; i++) {
        size_t count = (size_t)input[i]->x_hist_bins_count + input[i]->y_hist_bins_count;
        bins[i] = count ? m_malloc(count * sizeof(*bins[i])) : NULL;
        export_blob(input[i], &values[i], bins[i], 0);
        views[i] = (esp_vision_libs_blob_view_t) {
            &values[i], bins[i], count
        };
    }
    bool accept = false;
    void *state = a->result ? evl_native_pause() : NULL;
    esp_vision_libs_status_t status = a->callbacks->merge(a->callbacks->user, &views[0], &views[1], &accept);
    if (state) {
        evl_native_resume(state);
    }
    for (int i = 0; i < 2; i++)if (bins[i]) {
            m_free(bins[i]);
        }
    if (status != ESP_VISION_LIBS_OK) {
        evl_native_fail(ESP_VISION_LIBS_CALLBACK_ERROR);
    }
    return accept;
}
static esp_vision_libs_status_t deliver_blobs(blobs_args_t *args, list_t *results)
{
    if (list_size(results) > args->config->max_results) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    list_for_each(node, results) {
        const find_blobs_list_lnk_data_t *blob = list_get_data(node);
        size_t count = (size_t)blob->x_hist_bins_count + blob->y_hist_bins_count;
        uint32_t *bins = count ? m_malloc(count * sizeof(*bins)) : NULL;
        esp_vision_libs_blob_t value;
        export_blob(blob, &value, bins, 0);
        esp_vision_libs_blob_view_t view = {&value, bins, count};
        void *state = evl_native_pause();
        esp_vision_libs_status_t status = args->result(args->user, &view);
        evl_native_resume(state);
        if (bins) {
            m_free(bins);
        }
        if (status != ESP_VISION_LIBS_OK) {
            return ESP_VISION_LIBS_CALLBACK_ERROR;
        }
    }
    return ESP_VISION_LIBS_OK;
}

static esp_vision_libs_status_t blobs_execute(evl_imlib_scope_t *scope, void *opaque)
{
    blobs_args_t *a = opaque;
    const esp_vision_libs_blobs_config_t *c = a->config;
    esp_vision_libs_context_t context = evl_imlib_context(scope);
    if (!a->result) {
        if (evl_context_overlaps(context, a->out, sizeof(*a->out)) ||
                evl_context_overlaps(context, a->out->items, a->out->capacity * sizeof(*a->out->items)) ||
                evl_context_overlaps(context, a->histograms, sizeof(*a->histograms)) ||
                evl_context_overlaps(context, a->histograms->items, a->histograms->capacity * sizeof(*a->histograms->items))) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        a->started = true;
        a->out->count = 0;
        a->out->required_count = 0;
        a->histograms->count = 0;
        a->histograms->required_count = 0;
        if (a->callbacks && !a->out->capacity) {
            return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
        }
    }
    image_t image = a->result ? evl_image_borrow_or_stage(context, a->image) : evl_image_stage(a->image);
    rectangle_t roi = evl_image_roi(a->image, a->roi);
    list_t thresholds, results;
    evl_image_threshold_list(&c->thresholds, &thresholds);
    imlib_find_blobs(&results, &image, &roi, IM_MIN(c->x_stride, 32768U), IM_MIN(c->y_stride, 32768U), &thresholds, c->thresholds.invert, c->area_threshold, c->pixels_threshold, c->merge, c->margin, a->callbacks && a->callbacks->filter ? blob_filter : NULL, a->callbacks && a->callbacks->filter ? a : NULL, a->callbacks && a->callbacks->merge ? blob_merge : NULL, a->callbacks && a->callbacks->merge ? a : NULL, c->x_hist_bins_max, c->y_hist_bins_max);
    list_free(&thresholds);
    if (a->result) {
        return deliver_blobs(a, &results);
    }
    a->out->required_count = list_size(&results);
    size_t bins = 0;
    list_for_each(node, (&results)) {
        find_blobs_list_lnk_data_t *n = list_get_data(node);
        size_t count = (size_t)n->x_hist_bins_count + n->y_hist_bins_count;
        if (count > SIZE_MAX - bins) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        bins += count;
    }
    a->histograms->required_count = bins;
    if (a->out->required_count > a->out->capacity || a->out->required_count > c->max_results || bins > a->histograms->capacity) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    size_t index = 0, offset = 0;
    list_for_each(node, (&results)) {
        find_blobs_list_lnk_data_t *n = list_get_data(node);
        export_blob(n, &a->out->items[index++], a->histograms->items, offset);
        offset += (size_t)n->x_hist_bins_count + n->y_hist_bins_count;
    }
    a->out->count = index;
    a->histograms->count = bins;
    return ESP_VISION_LIBS_OK;
}
static bool blob_alias(const void *p, size_t bytes, const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi, const esp_vision_libs_blobs_config_t *c, const esp_vision_libs_blob_callbacks_t *callbacks)
{
    return evl_api_overlap(p, bytes, image, sizeof(*image)) || evl_api_overlap(p, bytes, image->data, image->size_bytes) || evl_api_overlap(p, bytes, roi, roi ? sizeof(*roi) : 0) || evl_api_overlap(p, bytes, c, sizeof(*c)) || evl_api_overlap(p, bytes, c->thresholds.items, c->thresholds.count * sizeof(*c->thresholds.items)) || evl_api_overlap(p, bytes, callbacks, callbacks ? sizeof(*callbacks) : 0);
}
esp_vision_libs_status_t evl_imlib_blobs_run(esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi, const esp_vision_libs_blobs_config_t *config, const esp_vision_libs_blob_callbacks_t *callbacks, esp_vision_libs_blob_buffer_t *out, esp_vision_libs_u32_buffer_t *histograms)
{
    if (blob_alias(out->items, out->capacity * sizeof(*out->items), image, roi, config, callbacks) || blob_alias(histograms->items, histograms->capacity * sizeof(*histograms->items), image, roi, config, callbacks)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (image->format > ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (!evl_image_thresholds_valid(&config->thresholds, image->format)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    blobs_args_t args = {.image = image, .roi = roi, .config = config, .callbacks = callbacks,
                         .out = out, .histograms = histograms};
    esp_vision_libs_status_t status = evl_native_execute(context, blobs_execute, &args);
    if (args.started && status != ESP_VISION_LIBS_OK) {
        out->count = histograms->count = 0;
        if (status != ESP_VISION_LIBS_BUFFER_TOO_SMALL) {
            out->required_count = histograms->required_count = 0;
        }
    }
    return status;
}

esp_vision_libs_status_t evl_imlib_blobs_each(esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_blobs_config_t *config, const esp_vision_libs_blob_callbacks_t *callbacks,
    esp_vision_libs_blob_result_fn result, void *user)
{
    if (image->format > ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (!evl_image_thresholds_valid(&config->thresholds, image->format)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    blobs_args_t args = {.image = image, .roi = roi, .config = config, .callbacks = callbacks,
                         .result = result, .user = user};
    if (context) {
        return evl_native_execute(context, blobs_execute, &args);
    }

    /* Native flood fill assigns the remaining workspace to its LIFO.
       Keep the firmware's previous capacity for deep connected regions. */
    size_t bytes = evl_image_row_bytes(image->width, image->format) * image->height;
    const size_t headroom = 512 * 1024;
    if (bytes > (SIZE_MAX - headroom) / 4) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    return evl_native_execute_temporary(bytes * 4 + headroom, false, blobs_execute, &args);
}
