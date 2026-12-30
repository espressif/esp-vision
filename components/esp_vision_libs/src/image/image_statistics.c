/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"
#include "validation_image.h"
#include <limits.h>
#include <string.h>

void evl_image_gray8_counts(const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi,
                            const esp_vision_libs_image_view_t *difference, uint32_t counts[256])
{
    const size_t x0 = roi ? (size_t)roi->x : 0, y0 = roi ? (size_t)roi->y : 0;
    const size_t x1 = roi ? x0 + (size_t)roi->width : image->width;
    const size_t y1 = roi ? y0 + (size_t)roi->height : image->height;
    memset(counts, 0, 256 * sizeof(*counts));
    uint64_t last_yield = evl_port_now_us();
    for (size_t y = y0; y < y1; ++y) {
        const uint8_t *row = (const uint8_t *)image->data + y * image->stride_bytes;
        if (difference) {
            const uint8_t *other = (const uint8_t *)difference->data + y * difference->stride_bytes;
            for (size_t x = x0; x < x1; ++x) {
                const int delta = (int)row[x] - other[x];
                ++counts[delta < 0 ? -delta : delta];
            }
        } else {
            size_t x = x0;
            for (; x1 - x >= 4; x += 4) {
                // Fetch the four indices together but keep dependent bin increments ordered.
                const unsigned a = row[x], b = row[x + 1], c = row[x + 2], d = row[x + 3];
                ++counts[a];
                ++counts[b];
                ++counts[c];
                ++counts[d];
            }
            for (; x < x1; ++x) {
                ++counts[row[x]];
            }
        }
        const uint64_t now = evl_port_now_us();
        if (now - last_yield >= UINT64_C(10000)) {
            evl_port_yield();
            last_yield = evl_port_now_us();
        }
    }
}

esp_vision_libs_status_t esp_vision_libs_image_histogram_workspace(
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_histogram_config_t *config,
    size_t *workspace_bytes)
{
    if (!evl_api_image(image) || !evl_api_array(config, 1, sizeof(*config)) ||
            !evl_api_histogram_config(config, image) ||
            !evl_api_array(workspace_bytes, 1, sizeof(*workspace_bytes)) ||
            (uintptr_t)workspace_bytes % _Alignof(size_t) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), image, sizeof(*image)) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), image->data, image->size_bytes) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), config, sizeof(*config)) ||
            evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), config->thresholds.items,
                            config->thresholds.count * sizeof(*config->thresholds.items)) ||
            (config->difference &&
             (evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), config->difference, sizeof(*config->difference)) ||
              evl_api_overlap(workspace_bytes, sizeof(*workspace_bytes), config->difference->data, config->difference->size_bytes)))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (image->format > ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    return evl_imlib_histogram_workspace(image, config, workspace_bytes);
}

esp_vision_libs_status_t esp_vision_libs_image_histogram(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_histogram_config_t *config,
    esp_vision_libs_histogram_buffer_t *out)
{
    if (!(context &&
            evl_api_image(image) &&
            evl_api_roi(roi, image->width, image->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            out &&
            evl_api_output(out, sizeof(*out), out->bins[0].items, out->bins[0].capacity, sizeof(float)) &&
            evl_api_output(out, sizeof(*out), out->bins[1].items, out->bins[1].capacity, sizeof(float)) &&
            evl_api_output(out, sizeof(*out), out->bins[2].items, out->bins[2].capacity, sizeof(float)) &&
            evl_api_histogram_config(config, image))) {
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
    if (evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out->bins[0].items, out->bins[0].capacity * sizeof(float), out->bins[1].items, out->bins[1].capacity * sizeof(float))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out->bins[0].items, out->bins[0].capacity * sizeof(float), out->bins[2].items, out->bins[2].capacity * sizeof(float))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out->bins[1].items, out->bins[1].capacity * sizeof(float), out->bins[2].items, out->bins[2].capacity * sizeof(float))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), config->thresholds.items,
                        config->thresholds.count * sizeof(*config->thresholds.items))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config->difference &&
            (evl_api_overlap(out, sizeof(*out), config->difference, sizeof(*config->difference)) ||
             evl_api_overlap(out, sizeof(*out), config->difference->data, config->difference->size_bytes))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_image_backend_statistics_run(context, image, roi, config, out, NULL);
}

esp_vision_libs_status_t esp_vision_libs_image_statistics(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_histogram_config_t *config,
    esp_vision_libs_statistics_t *out)
{
    if (!(evl_api_image(image) &&
            evl_api_roi(roi, image->width, image->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_array(out, 1, sizeof(*out)) &&
            evl_api_histogram_config(config, image))) {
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
    if (evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), config->thresholds.items,
                        config->thresholds.count * sizeof(*config->thresholds.items))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config->difference &&
            (evl_api_overlap(out, sizeof(*out), config->difference, sizeof(*config->difference)) ||
             evl_api_overlap(out, sizeof(*out), config->difference->data, config->difference->size_bytes))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_image_backend_statistics_run(context, image, roi, config, NULL, out);
}

esp_vision_libs_status_t esp_vision_libs_histogram_percentile(
    const esp_vision_libs_histogram_view_t *histogram,
    float percentile,
    esp_vision_libs_channel_values_t *out)
{
    if (!(evl_api_histogram(histogram) &&
            evl_api_array(out, 1, sizeof(*out)) &&
            evl_api_unit(percentile))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (histogram && evl_api_overlap(out, sizeof(*out), histogram, sizeof(*histogram))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < 3; ++i) {
        if (evl_api_overlap(out, sizeof(*out), histogram->bins[i], histogram->bin_count[i] * sizeof(float))) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    return evl_image_backend_histogram_values(histogram, percentile, false, out);
}

esp_vision_libs_status_t esp_vision_libs_histogram_threshold(
    const esp_vision_libs_histogram_view_t *histogram,
    esp_vision_libs_channel_values_t *out)
{
    if (!(evl_api_histogram(histogram) &&
            evl_api_array(out, 1, sizeof(*out)))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (histogram && evl_api_overlap(out, sizeof(*out), histogram, sizeof(*histogram))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < 3; ++i) {
        if (evl_api_overlap(out, sizeof(*out), histogram->bins[i], histogram->bin_count[i] * sizeof(float))) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    return evl_image_backend_histogram_values(histogram, 0, true, out);
}

esp_vision_libs_status_t esp_vision_libs_histogram_statistics(
    const esp_vision_libs_histogram_view_t *histogram,
    esp_vision_libs_statistics_t *out)
{
    if (!(evl_api_histogram(histogram) &&
            evl_api_array(out, 1, sizeof(*out)))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (histogram && evl_api_overlap(out, sizeof(*out), histogram, sizeof(*histogram))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < 3; ++i) {
        if (evl_api_overlap(out, sizeof(*out), histogram->bins[i], histogram->bin_count[i] * sizeof(float))) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    return evl_image_backend_histogram_statistics(histogram, out);
}
esp_vision_libs_status_t esp_vision_libs_image_regression(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_regression_config_t *config,
    esp_vision_libs_regression_result_t *out)
{
    if (!(context &&
            evl_api_image(image) &&
            evl_api_roi(roi, image->width, image->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_array(out, 1, sizeof(*out)) &&
            evl_api_thresholds(&config->thresholds) &&
            config->x_stride >= 1 &&
            config->y_stride >= 1)) {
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
    if (evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), config->thresholds.items,
                        config->thresholds.count * sizeof(*config->thresholds.items))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (image->format > ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    return evl_image_backend_regression_run(context, image, roi, config, out);
}
