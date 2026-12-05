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
#include "esp_vision_libs/task/blob.h"
#include "esp_vision_libs/task/geometry.h"
#include "esp_vision_libs/task/tag.h"
#include "esp_vision_libs/task/template.h"
#include "esp_vision_libs/task/barcode.h"
#include "image_features_backend.h"
#include "validation_image.h"
static bool valid_blobs_request(const esp_vision_libs_image_view_t *image,
                                const esp_vision_libs_rect_t *roi,
                                const esp_vision_libs_blobs_config_t *config,
                                const esp_vision_libs_blob_callbacks_t *callbacks)
{
    return evl_api_image(image) &&
           evl_api_roi(roi, image->width, image->height) &&
           evl_api_array(config, 1, sizeof(*config)) &&
           (!callbacks || evl_api_array(callbacks, 1, sizeof(*callbacks))) &&
           evl_api_thresholds(&config->thresholds) &&
           config->thresholds.count <= 32 &&
           config->x_stride >= 1 && config->y_stride >= 1 &&
           config->max_results >= 1 &&
           config->x_hist_bins_max <= 65535 && config->y_hist_bins_max <= 65535;
}

esp_vision_libs_status_t esp_vision_libs_find_blobs(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_blobs_config_t *config,
    const esp_vision_libs_blob_callbacks_t *callbacks,
    esp_vision_libs_blob_buffer_t *out,
    esp_vision_libs_u32_buffer_t *histogram_bins)
{
    if (!context || !valid_blobs_request(image, roi, config, callbacks) ||
            !out || !evl_api_output(out, sizeof(*out), out->items, out->capacity, sizeof(*out->items)) ||
            !histogram_bins || !evl_api_output(histogram_bins, sizeof(*histogram_bins), histogram_bins->items,
                                               histogram_bins->capacity, sizeof(*histogram_bins->items))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (image && evl_api_overlap(out, sizeof(*out), image, sizeof(*image))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (roi && evl_api_overlap(out, sizeof(*out), roi, sizeof(*roi))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config && evl_api_overlap(out, sizeof(*out), config, sizeof(*config))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (callbacks && evl_api_overlap(out, sizeof(*out), callbacks, sizeof(*callbacks))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (image && evl_api_overlap(histogram_bins, sizeof(*histogram_bins), image, sizeof(*image))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (roi && evl_api_overlap(histogram_bins, sizeof(*histogram_bins), roi, sizeof(*roi))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config && evl_api_overlap(histogram_bins, sizeof(*histogram_bins), config, sizeof(*config))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (callbacks && evl_api_overlap(histogram_bins, sizeof(*histogram_bins), callbacks, sizeof(*callbacks))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(histogram_bins, sizeof(*histogram_bins), image->data, image->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), histogram_bins, sizeof(*histogram_bins))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), histogram_bins->items, histogram_bins->capacity * sizeof(*histogram_bins->items))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out->items, out->capacity * sizeof(*out->items), histogram_bins, sizeof(*histogram_bins))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out->items, out->capacity * sizeof(*out->items), histogram_bins->items, histogram_bins->capacity * sizeof(*histogram_bins->items))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), config->thresholds.items,
                        config->thresholds.count * sizeof(*config->thresholds.items))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(histogram_bins, sizeof(*histogram_bins), config->thresholds.items,
                        config->thresholds.count * sizeof(*config->thresholds.items))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_imlib_blobs_run(context, image, roi, config, callbacks, out, histogram_bins);
}

esp_vision_libs_status_t esp_vision_libs_find_blobs_each(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_blobs_config_t *config,
    const esp_vision_libs_blob_callbacks_t *callbacks,
    esp_vision_libs_blob_result_fn result,
    void *user)
{
    if (!result || !valid_blobs_request(image, roi, config, callbacks)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_imlib_blobs_each(context, image, roi, config, callbacks, result, user);
}
