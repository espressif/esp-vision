/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "py_libs_statistics.h"
#include "py_libs.h"
#include "esp_vision_libs/task/template.h"

static esp_vision_libs_histogram_view_t histogram_view(uint32_t format, const histogram_t *histogram)
{
    return (esp_vision_libs_histogram_view_t) {
        .channels = format == PIXFORMAT_BINARY ? ESP_VISION_LIBS_CHANNEL_BINARY :
                    format == PIXFORMAT_GRAYSCALE ? ESP_VISION_LIBS_CHANNEL_GRAY : ESP_VISION_LIBS_CHANNEL_LAB,
                    .bin_count = {histogram->LBinCount, histogram->ABinCount, histogram->BBinCount},
                    .bins = {histogram->LBins, histogram->ABins, histogram->BBins},
    };
}

void py_libs_get_histogram(histogram_t *out, image_t *image, rectangle_t *roi, list_t *thresholds, bool invert, image_t *difference)
{
    esp_vision_libs_image_view_t source = py_libs_image(image);
    esp_vision_libs_image_view_t other = difference ? py_libs_image(difference) : (esp_vision_libs_image_view_t) {
        0
    };
    esp_vision_libs_rect_t area = py_libs_roi(roi);
    esp_vision_libs_threshold_t items[32];
    esp_vision_libs_histogram_config_t config = {
        .thresholds = py_libs_thresholds(thresholds, invert, items, image),
        .bin_count = {out->LBinCount, out->ABinCount, out->BBinCount},
        .difference = difference ? &other : NULL,
    };
    esp_vision_libs_histogram_buffer_t result = {
        .bins = {{.items = out->LBins, .capacity = out->LBinCount},
            {.items = out->ABins, .capacity = out->ABinCount},
            {.items = out->BBins, .capacity = out->BBinCount}
        },
    };
    size_t workspace;
    if (source.format == ESP_VISION_LIBS_GRAY8 && config.bin_count[0] <= 256) {
        workspace = 2048;
    } else if (source.format == ESP_VISION_LIBS_RGB565_LE &&
               config.bin_count[0] <= COLOR_L_MAX - COLOR_L_MIN + 1 &&
               config.bin_count[1] <= COLOR_A_MAX - COLOR_A_MIN + 1 &&
               config.bin_count[2] <= COLOR_B_MAX - COLOR_B_MIN + 1) {
        workspace = 4096;
    } else {
        workspace = py_libs_workspace(image);
    }
    esp_vision_libs_context_t context = py_libs_context(workspace);
    py_libs_finish(context, esp_vision_libs_image_histogram(context, &source, &area, &config, &result));
}

void py_libs_get_percentile(percentile_t *out, uint32_t format, histogram_t *histogram, float fraction)
{
    esp_vision_libs_histogram_view_t view = histogram_view(format, histogram);
    esp_vision_libs_channel_values_t values;
    py_libs_check(esp_vision_libs_histogram_percentile(&view, fraction, &values));
    *out = (percentile_t) {
        values.values[0], values.values[1], values.values[2]
    };
}

void py_libs_get_threshold(threshold_t *out, uint32_t format, histogram_t *histogram)
{
    esp_vision_libs_histogram_view_t view = histogram_view(format, histogram);
    esp_vision_libs_channel_values_t values;
    py_libs_check(esp_vision_libs_histogram_threshold(&view, &values));
    *out = (threshold_t) {
        values.values[0], values.values[1], values.values[2]
    };
}

static void statistics_to_python(statistics_t *out, esp_vision_libs_statistics_t result)
{
    out->LMean = result.values[0].mean;
    out->LMedian = result.values[0].median;
    out->LMode = result.values[0].mode;
    out->LSTDev = result.values[0].stdev;
    out->LMin = result.values[0].min;
    out->LMax = result.values[0].max;
    out->LLQ = result.values[0].lower_quartile;
    out->LUQ = result.values[0].upper_quartile;
    out->AMean = result.values[1].mean;
    out->AMedian = result.values[1].median;
    out->AMode = result.values[1].mode;
    out->ASTDev = result.values[1].stdev;
    out->AMin = result.values[1].min;
    out->AMax = result.values[1].max;
    out->ALQ = result.values[1].lower_quartile;
    out->AUQ = result.values[1].upper_quartile;
    out->BMean = result.values[2].mean;
    out->BMedian = result.values[2].median;
    out->BMode = result.values[2].mode;
    out->BSTDev = result.values[2].stdev;
    out->BMin = result.values[2].min;
    out->BMax = result.values[2].max;
    out->BLQ = result.values[2].lower_quartile;
    out->BUQ = result.values[2].upper_quartile;
}

void py_libs_get_statistics(statistics_t *out, uint32_t format, histogram_t *histogram)
{
    esp_vision_libs_histogram_view_t view = histogram_view(format, histogram);
    esp_vision_libs_statistics_t result;
    py_libs_check(esp_vision_libs_histogram_statistics(&view, &result));
    statistics_to_python(out, result);
}

void py_libs_image_statistics(statistics_t *out, image_t *image, rectangle_t *roi, list_t *thresholds,
                              bool invert, image_t *difference, const histogram_t *bins)
{
    esp_vision_libs_image_view_t source = py_libs_image(image);
    esp_vision_libs_image_view_t other = difference ? py_libs_image(difference) : (esp_vision_libs_image_view_t) {
        0
    };
    esp_vision_libs_rect_t area = py_libs_roi(roi);
    esp_vision_libs_threshold_t items[32];
    esp_vision_libs_histogram_config_t config = {
        .thresholds = py_libs_thresholds(thresholds, invert, items, image),
        .bin_count = {bins->LBinCount, bins->ABinCount, bins->BBinCount},
        .difference = difference ? &other : NULL,
    };
    list_free(thresholds);
    esp_vision_libs_statistics_t result;
    py_libs_check(esp_vision_libs_image_statistics(NULL, &source, &area, &config, &result));
    statistics_to_python(out, result);
}

bool py_libs_get_regression(find_lines_list_lnk_data_t *out, image_t *image, rectangle_t *roi,
                            unsigned x_stride, unsigned y_stride, list_t *thresholds, bool invert,
                            unsigned area_threshold, unsigned pixels_threshold, bool robust)
{
    esp_vision_libs_image_view_t source = py_libs_image(image);
    esp_vision_libs_rect_t area = py_libs_roi(roi);
    esp_vision_libs_threshold_t items[32];
    esp_vision_libs_regression_config_t config = {
        .thresholds = py_libs_thresholds(thresholds, invert, items, image), .x_stride = x_stride, .y_stride = y_stride,
        .area_threshold = area_threshold, .pixels_threshold = pixels_threshold, .robust = robust,
    };
    esp_vision_libs_regression_result_t result;
    const size_t alignment = source.format == ESP_VISION_LIBS_GRAY1 ? 4 :
                             source.format == ESP_VISION_LIBS_RGB565_LE ? 2 : 1;
    const bool borrow = !robust && source.format <= ESP_VISION_LIBS_RGB565_LE &&
                        (uintptr_t)source.data % alignment == 0;
    esp_vision_libs_context_t context = py_libs_context(borrow ? 0 : py_libs_workspace(image));
    py_libs_finish(context, esp_vision_libs_image_regression(context, &source, &area, &config, &result));
    if (result.valid) {
        out->line = (line_t) {
            result.line.segment.p1.x, result.line.segment.p1.y,
                                      result.line.segment.p2.x, result.line.segment.p2.y
        };
        out->magnitude = result.line.magnitude;
        out->theta = result.line.theta_degrees;
        out->rho = result.line.rho;
    }
    return result.valid;
}

void py_libs_edges(image_t *image, rectangle_t *roi, int low, int high, bool canny)
{
    esp_vision_libs_image_view_t source = py_libs_image(image);
    esp_vision_libs_image_buffer_t destination = py_libs_buffer(image);
    esp_vision_libs_rect_t area = py_libs_roi(roi);
    esp_vision_libs_edges_config_t config = {canny ? ESP_VISION_LIBS_EDGE_CANNY : ESP_VISION_LIBS_EDGE_SIMPLE, low, high};
    size_t workspace = (size_t)image->w * 3;
    if (canny) {
        py_libs_check(esp_vision_libs_image_canny_workspace(&source, &area, &workspace));
    }
    esp_vision_libs_context_t context = py_libs_context(workspace);
    py_libs_finish(context, esp_vision_libs_image_edges(context, &source, &area, &config, &destination));
}

#if ESP_VISION_LIBS_HAS_FEATURES
float py_libs_template(image_t *image, image_t *needle, rectangle_t *roi, int step, rectangle_t *out, bool downsample)
{
    esp_vision_libs_image_view_t source = py_libs_image(image), pattern = py_libs_image(needle);
    esp_vision_libs_rect_t area = roi ? py_libs_roi(roi) : (esp_vision_libs_rect_t) {
        0
    };
    esp_vision_libs_template_config_t config = {
        .method = downsample ? ESP_VISION_LIBS_SEARCH_DS : ESP_VISION_LIBS_SEARCH_EX, .threshold = -1, .step = step,
    };
    esp_vision_libs_template_result_t result;
    size_t workspace;
    const esp_vision_libs_rect_t *search = roi ? &area : NULL;
    esp_vision_libs_status_t status = esp_vision_libs_match_template_workspace(&source, &pattern, search, &config, &workspace);
    if (status == ESP_VISION_LIBS_UNSUPPORTED) {
        workspace = py_libs_workspace(image);
    } else {
        py_libs_check(status);
    }
    esp_vision_libs_context_t context = py_libs_context(workspace);
    py_libs_finish(context, esp_vision_libs_match_template(context, &source, &pattern, search, &config, &result));
    *out = (rectangle_t) {
        result.box.x, result.box.y, result.box.width, result.box.height
    };
    return result.correlation;
}

void py_libs_find_eye(image_t *image, point_t *center, rectangle_t *roi)
{
    esp_vision_libs_image_view_t source = py_libs_image(image);
    esp_vision_libs_rect_t area = py_libs_roi(roi);
    esp_vision_libs_eye_result_t result;
    esp_vision_libs_context_t context = py_libs_context(py_libs_workspace(image));
    py_libs_finish(context, esp_vision_libs_find_eye(context, &source, &area, &result));
    *center = (point_t) {
        result.center.x, result.center.y
    };
}
#endif
