/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "postprocess.hpp"
#include "espdl_backend.hpp"
#include "dl_math.hpp"
#include <algorithm>
#include <cmath>
#include <climits>

static int raw(dl::TensorBase *t, size_t i)
{
    return t->dtype == dl::DATA_TYPE_INT8 ? t->get_element_ptr<int8_t>()[i] : t->get_element_ptr<int16_t>()[i];
}
static float value(dl::TensorBase *t, size_t i)
{
    return std::ldexp(float(raw(t, i)), t->get_exponent());
}
static int score_limit(dl::TensorBase *t, float threshold, bool pico)
{
    /* Saturate endpoint thresholds before conversion; casting +/-infinity to
     * an integer is undefined. Interior thresholds match the backend quantizer. */
    const float v = pico ? threshold * threshold : threshold == 0 ? -INFINITY : threshold == 1 ? INFINITY : dl::math::inverse_sigmoid(threshold);
    const float scaled = std::ldexp(v, -t->get_exponent());
    const int lo = t->dtype == dl::DATA_TYPE_INT8 ? INT8_MIN : INT16_MIN;
    const int hi = t->dtype == dl::DATA_TYPE_INT8 ? INT8_MAX : INT16_MAX;
    if (scaled <= lo) {
        return lo;
    }
    if (scaled >= hi) {
        return hi;
    }
    return dl::tool::round(scaled);
}
static bool score_passes(dl::TensorBase *tensor, size_t index, float threshold, bool pico, bool inclusive, int limit)
{
    const int quantized = raw(tensor, index);
    if (threshold == 0.0f || threshold == 1.0f) {
        const float unscaled = value(tensor, index);
        const float probability = pico ? std::sqrt(unscaled) : dl::math::sigmoid(unscaled);
        return std::isfinite(probability) && probability >= threshold;
    }
    return inclusive ? quantized >= limit : quantized > limit;
}
static bool integer(float v, int *out)
{
    if (!std::isfinite(v) || double(v) < INT_MIN || double(v) > INT_MAX) {
        return false;
    }
    *out = int(v);
    return true;
}
static bool decode(esp_vision_libs_model_t m, evl_candidate &c, dl::TensorBase *score, dl::TensorBase *box)
{
    const int stride = 8 << c.stage, width = score->shape[2];
    const int x = c.cell % width, y = c.cell / width;
    const float cx = x * stride + stride / 2, cy = y * stride + stride / 2;
    const bool pico = m->task_family == ESP_VISION_LIBS_PEDESTRIAN;
    const float s = value(score, c.cell * score->shape[3] + c.category);
    c.score = pico ? std::sqrt(s) : dl::math::sigmoid(s);
    const int channels = box->shape[3], bins = channels / 4;
    float distances[4];
    if (channels == 4) {
        for (int i = 0; i < 4; ++i) {
            distances[i] = value(box, c.cell * 4 + i);
        }
    } else {
        float distribution[64];
        for (int i = 0; i < channels; ++i) {
            distribution[i] = value(box, c.cell * channels + i);
        }
        for (int i = 0; i < 4; ++i) {
            distances[i] = dl::math::dfl_integral(distribution + i * bins, bins - 1);
        }
    }
    const int left = pico ? 0 : m->border_left, top = pico ? 0 : m->border_top;
    return std::isfinite(c.score) &&
           integer((cx - distances[0] * stride - left) * m->inverse_x, &c.box[0]) &&
           integer((cy - distances[1] * stride - top) * m->inverse_y, &c.box[1]) &&
           integer((cx + distances[2] * stride - left) * m->inverse_x, &c.box[2]) &&
           integer((cy + distances[3] * stride - top) * m->inverse_y, &c.box[3]) &&
           c.box[2] >= c.box[0] && c.box[3] >= c.box[1];
}
static float overlap(const evl_candidate &a, const evl_candidate &b)
{
    const double iw = double(std::min(a.box[2], b.box[2])) - std::max(a.box[0], b.box[0]) + 1;
    const double ih = double(std::min(a.box[3], b.box[3])) - std::max(a.box[1], b.box[1]) + 1;
    if (iw <= 0 || ih <= 0) {
        return 0;
    }
    const double area_a = (double(a.box[2]) - a.box[0] + 1) * (double(a.box[3]) - a.box[1] + 1);
    const double area_b = (double(b.box[2]) - b.box[0] + 1) * (double(b.box[3]) - b.box[1] + 1);
    /* Match the legacy float quotient while computing areas without signed
     * integer overflow on a malformed but finite model output. */
    return float(iw * ih) / float(area_a + area_b - iw * ih);
}
esp_vision_libs_status_t evl_candidates(esp_vision_libs_model_t m, float threshold, float nms,
                                        size_t maximum, evl_candidate **out, size_t *count)
{
    *out = nullptr;
    *count = 0;
    auto *b = static_cast<evl_espdl_backend *>(m->backend);
    dl::TensorBase *scores[3], *boxes[3];
    int limits[3];
    const bool pico = m->task_family == ESP_VISION_LIBS_PEDESTRIAN;
    const bool inclusive = m->task_family == ESP_VISION_LIBS_ESPDET;
    const char *score_names[] = {"score0", "score1", "score2"};
    const char *box_names[] = {"box0", "box1", "box2"}, *pico_names[] = {"bbox0", "bbox1", "bbox2"};
    size_t required = 0;
    for (int stage = 0; stage < 3; ++stage) {
        scores[stage] = b->graph->get_output(score_names[stage]);
        boxes[stage] = b->graph->get_output(pico ? pico_names[stage] : box_names[stage]);
        auto *s = scores[stage];
        limits[stage] = score_limit(s, threshold, pico);
        const size_t n = size_t(s->shape[1]) * s->shape[2] * s->shape[3];
        for (size_t i = 0; i < n; ++i) {
            if (score_passes(s, i, threshold, pico, inclusive, limits[stage])) {
                if (++required > SIZE_MAX / sizeof(evl_candidate)) {
                    return ESP_VISION_LIBS_NO_MEMORY;
                }
            }
        }
    }
    if (!required) {
        return ESP_VISION_LIBS_OK;
    }
    void *storage = nullptr;
    auto status = evl_workspace_alloc(m->context, EVL_POOL_PSRAM, required * sizeof(evl_candidate), alignof(evl_candidate), &storage);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    auto *items = static_cast<evl_candidate *>(storage);
    size_t at = 0, order = 0;
    for (int stage = 0; stage < 3; ++stage) {
        auto *s = scores[stage];
        const size_t n = size_t(s->shape[1]) * s->shape[2] * s->shape[3];
        for (size_t i = 0; i < n; ++i, ++order) {
            if (!score_passes(s, i, threshold, pico, inclusive, limits[stage])) {
                continue;
            }
            auto &c = items[at++];
            c = {};
            c.category = i % s->shape[3];
            c.cell = i / s->shape[3];
            c.stage = stage;
            c.order = order;
            if (!decode(m, c, s, boxes[stage])) {
                return ESP_VISION_LIBS_BACKEND_ERROR;
            }
        }
    }
    std::sort(items, items + required, [](const evl_candidate & a, const evl_candidate & b) {
        return a.score > b.score || (a.score == b.score && a.order < b.order);
    });
    size_t kept = 0;
    for (size_t i = 0; i < required && kept < maximum; ++i) {
        if (items[i].suppressed) {
            continue;
        }
        for (size_t j = i + 1; j < required; ++j) {
            if (!items[j].suppressed && overlap(items[i], items[j]) > nms) {
                items[j].suppressed = true;
            }
        }
        if (kept != i) {
            items[kept] = items[i];
        }
        ++kept;
    }
    *out = items;
    *count = kept;
    return ESP_VISION_LIBS_OK;
}
esp_vision_libs_detection_t evl_detection(const evl_candidate &c, const esp_vision_libs_image_view_t *image)
{
    int x0 = std::max(0, std::min<int>(image->width - 1, c.box[0])), y0 = std::max(0, std::min<int>(image->height - 1, c.box[1]));
    int x1 = std::max(0, std::min<int>(image->width - 1, c.box[2])), y1 = std::max(0, std::min<int>(image->height - 1, c.box[3]));
    return {{x0, y0, x1 - x0 + 1, y1 - y0 + 1}, std::min(1.0f, std::max(0.0f, c.score)), c.category};
}
esp_vision_libs_status_t evl_pose_points(esp_vision_libs_model_t m, const evl_candidate &c,
                                         const esp_vision_libs_image_view_t *image, float threshold, esp_vision_libs_keypoint_t *out)
{
    auto *b = static_cast<evl_espdl_backend *>(m->backend);
    const char *names[] = {"kpt0", "kpt1", "kpt2"};
    auto *t = b->graph->get_output(names[c.stage]);
    const int stride = 8 << c.stage;
    const int x = c.cell % t->shape[2], y = c.cell / t->shape[2];
    for (int k = 0; k < 17; ++k) {
        out[k] = {};
        const size_t i = c.cell * 51 + k * 3;
        const float confidence = value(t, i + 2);
        if (!std::isfinite(confidence)) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        /* Quantized visibility can extend beyond probability endpoints.
         * Preserve the backend threshold decision; only publish bounded scores. */
        if (confidence < threshold) {
            continue;
        }
        int px, py;
        if (!integer((value(t, i) * 2 * stride + x * stride - m->border_left) * m->inverse_x, &px) ||
                !integer((value(t, i + 1) * 2 * stride + y * stride - m->border_top) * m->inverse_y, &py)) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        out[k] = {float(std::max(0, std::min<int>(image->width - 1, px))), float(std::max(0, std::min<int>(image->height - 1, py))), std::min(1.0f, std::max(0.0f, confidence)), true};
    }
    return ESP_VISION_LIBS_OK;
}
