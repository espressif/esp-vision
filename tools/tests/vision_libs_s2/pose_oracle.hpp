/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "dl_model_base.hpp"
#include "dl_image_preprocessor.hpp"
#include "dl_detect_postprocessor.hpp"
#include <array>
#include <algorithm>
#include <cmath>
#include <vector>

using pose_confidences = std::array<float, 17>;
static float reference_quantized(dl::TensorBase *tensor, size_t index)
{
    const float q = tensor->dtype == dl::DATA_TYPE_INT8 ? tensor->get_element_ptr<int8_t>()[index] : tensor->get_element_ptr<int16_t>()[index];
    return std::ldexp(q, tensor->get_exponent());
}

/* The old postprocessor returns coordinates but drops visibility. Locate its
 * selected anchor by all 34 coordinates plus class score, then independently
 * retain the corresponding quantized visibility. Ambiguous matches with
 * different visibility fail rather than accepting an arbitrary anchor. */
static bool reference_pose_confidences(dl::Model &model, dl::image::ImagePreprocessor &preprocessor,
                                       const std::vector<dl::detect::result_t> &detections, int width, int height,
                                       std::vector<pose_confidences> &output)
{
    for (const auto &detection : detections) {
        bool found = false;
        pose_confidences selected{};
        for (int stage = 0; stage < 3; ++stage) {
            auto *scores = model.get_output("score" + std::to_string(stage));
            auto *points = model.get_output("kpt" + std::to_string(stage));
            if (!scores || !points || detection.keypoint.size() != 34) {
                return false;
            }
            const int stride = 8 << stage;
            for (int y = 0; y < scores->shape[1]; ++y) {
                for (int x = 0; x < scores->shape[2]; ++x) {
                    const size_t cell = size_t(y) * scores->shape[2] + x;
                    const float confidence = 1.0f / (1.0f + std::exp(-reference_quantized(scores, cell * scores->shape[3] + detection.category)));
                    if (std::fabs(confidence - detection.score) > 0.000001f) {
                        continue;
                    }
                    pose_confidences candidate{};
                    bool match = true;
                    for (int k = 0; k < 17; ++k) {
                        const size_t offset = cell * 51 + k * 3;
                        candidate[k] = reference_quantized(points, offset + 2);
                        int px = 0, py = 0;
                        if (candidate[k] >= 0.5f) {
                            px = int((reference_quantized(points, offset) * 2.0 * stride + x * stride - preprocessor.get_border_left()) * preprocessor.get_resize_scale_x(true));
                            py = int((reference_quantized(points, offset + 1) * 2.0 * stride + y * stride - preprocessor.get_border_top()) * preprocessor.get_resize_scale_y(true));
                            px = std::max(0, std::min(width - 1, px));
                            py = std::max(0, std::min(height - 1, py));
                        }
                        match &= px == detection.keypoint[k * 2] && py == detection.keypoint[k * 2 + 1];
                    }
                    if (!match) {
                        continue;
                    }
                    if (found && candidate != selected) {
                        return false;
                    }
                    selected = candidate; found = true;
                }
            }
        }
        if (!found) {
            return false;
        }
        output.push_back(selected);
    }
    return true;
}
