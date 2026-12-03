/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "esp_vision_libs/model/model.h"
#include "esp_vision_libs/task/results.h"
#include "dl_image_preprocessor.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <string>
#include <vector>

struct ocr_expected {
    std::vector<esp_vision_libs_ocr_region_t> regions;
    std::string text;
    float score = 0;
};

/* Independent full-image breadth-first components. Production uses streaming
 * row labels, so this oracle exercises topology and merging through a different
 * algorithm. Four-neighbor connectivity and expansion are frozen contracts. */
static void reference_ocr_regions(ocr_expected &out, const int8_t *values, int width, int height,
                                  float scale, dl::image::ImagePreprocessor &preprocessor, int model_width, int model_height,
                                  int image_width, int image_height)
{
    std::vector<bool> visited(static_cast<size_t>(width) * height);
    std::vector<int> pending;
    for (int start = 0; start < width * height; ++start) {
        if (visited[start] || values[start] * scale < 0.3f) {
            continue;
        }
        pending.clear(); pending.push_back(start); visited[start] = true;
        int left = width, top = height, right = 0, bottom = 0;
        double score = 0;
        for (size_t index = 0; index < pending.size(); ++index) {
            const int position = pending[index], x = position % width, y = position / width;
            left = std::min(left, x); right = std::max(right, x);
            top = std::min(top, y); bottom = std::max(bottom, y);
            score += values[position] * double(scale);
            const int neighbor_x[4] = {x - 1, x + 1, x, x};
            const int neighbor_y[4] = {y, y, y - 1, y + 1};
            for (unsigned direction = 0; direction < 4; ++direction) {
                const int nx = neighbor_x[direction], ny = neighbor_y[direction];
                if (nx < 0 || ny < 0 || nx >= width || ny >= height) {
                    continue;
                }
                const int next = ny * width + nx;
                if (!visited[next] && values[next] * scale >= 0.3f) {
                    visited[next] = true;
                    pending.push_back(next);
                }
            }
        }
        score /= pending.size();
        const int box_width = right - left + 1, box_height = bottom - top + 1;
        if (box_width < 3 || box_height < 3 || score < 0.5) {
            continue;
        }
        const float pad = box_width * box_height * 1.5f / (2 * (box_width + box_height));
        float x0 = std::max(0.0f, left - pad) / width;
        float y0 = std::max(0.0f, top - pad) / height;
        float x1 = std::min(float(width), right + 1 + pad) / width;
        float y1 = std::min(float(height), bottom + 1 + pad) / height;
        x0 = (x0 * model_width - preprocessor.get_border_left()) * preprocessor.get_resize_scale_x(true);
        y0 = (y0 * model_height - preprocessor.get_border_top()) * preprocessor.get_resize_scale_y(true);
        x1 = (x1 * model_width - preprocessor.get_border_left()) * preprocessor.get_resize_scale_x(true);
        y1 = (y1 * model_height - preprocessor.get_border_top()) * preprocessor.get_resize_scale_y(true);
        const int ix = int(std::floor(std::clamp(x0, 0.0f, float(image_width))));
        const int iy = int(std::floor(std::clamp(y0, 0.0f, float(image_height))));
        const int ex = int(std::ceil(std::clamp(x1, float(ix), float(image_width))));
        const int ey = int(std::ceil(std::clamp(y1, float(iy), float(image_height))));
        out.regions.push_back({{ix, iy, ex - ix, ey - iy}, {}, float(score)});
    }
    std::stable_sort(out.regions.begin(), out.regions.end(), [](const auto & a, const auto & b) {
        return a.score > b.score;
    });
}

static void reference_ocr_text(ocr_expected &out, const int8_t *values, size_t steps,
                               size_t classes, float scale, const uint8_t *dictionary, size_t dictionary_bytes)
{
    assert(dictionary && dictionary_bytes >= classes * 4);
    size_t previous = 0, emitted = 0;
    double confidence = 0;
    for (size_t step = 0; step < steps; ++step) {
        const auto *row = values + step * classes;
        const size_t label = static_cast<size_t>(std::max_element(row, row + classes) - row);
        if (label && label != previous) {
            double denominator = 0;
            for (size_t i = 0; i < classes; ++i) {
                denominator += std::exp((row[i] - row[label]) * double(scale));
            }
            confidence += 1.0 / denominator;
            ++emitted;
            const auto *record = dictionary + label * 4;
            size_t bytes = 0;
            while (bytes < 4 && record[bytes]) {
                ++bytes;
            }
            out.text.append(reinterpret_cast<const char *>(record), bytes);
        }
        previous = label;
    }
    out.score = emitted ? float(confidence / emitted) : 0;
}
