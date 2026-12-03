/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs/model/model.h"
#include "esp_vision_libs/task/results.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <climits>
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <initializer_list>
namespace dl {
enum { DATA_TYPE_INT8, DATA_TYPE_INT16 };
struct TensorBase {
    int dtype, exponent;
    void *data;
    int get_exponent() const
    {
        return exponent;
    }
    template<typename T> T *get_element_ptr()
    {
        return static_cast<T *>(data);
    }
};
namespace math {
float inverse_sigmoid(float x)
{
    return std::log(x / (1.0f - x));
}
float sigmoid(float x)
{
    return 1.0f / (1.0f + std::exp(-x));
}
}
namespace tool {
int round(float x)
{
    return int(std::nearbyint(x));
}
}
}
/* Generated include contains the actual production raw/value/score helpers;
 * only TensorBase storage and the elementary backend math are host stand-ins. */
#include "score_helpers.inc"
static void expect(int dtype, int exponent, int quantized, float threshold, bool pico, bool expected)
{
    int8_t small = int8_t(quantized);
    int16_t large = int16_t(quantized);
    dl::TensorBase tensor{dtype, exponent, dtype == dl::DATA_TYPE_INT8 ? static_cast<void *>(&small) : static_cast<void *>(&large)};
    const int limit = score_limit(&tensor, threshold, pico);
    for (const bool inclusive : {
                false, true
            }) {
        assert(score_passes(&tensor, 0, threshold, pico, inclusive, limit) == expected);
    }
}
int main()
{
    /* Finite logits +/-8 yield probabilities strictly between 0 and 1.
     * Saturating a threshold to INT8 limits must not reverse that decision. */
    expect(dl::DATA_TYPE_INT8, -4, 127, 1, false, false);
    expect(dl::DATA_TYPE_INT8, -4, -128, 0, false, true);
    expect(dl::DATA_TYPE_INT16, -12, 32767, 1, false, false);
    expect(dl::DATA_TYPE_INT16, -12, -32768, 0, false, true);
    /* Pico stores squared confidence; 64/64 is exactly one, 63/64 is not. */
    expect(dl::DATA_TYPE_INT8, -6, 0, 0, true, true);
    expect(dl::DATA_TYPE_INT8, -6, 63, 1, true, false);
    expect(dl::DATA_TYPE_INT8, -6, 64, 1, true, true);
    expect(dl::DATA_TYPE_INT8, -6, -1, 0, true, false);
    expect(dl::DATA_TYPE_INT16, -14, 16383, 1, true, false);
    expect(dl::DATA_TYPE_INT16, -14, 16384, 1, true, true);
    /* Interior thresholds retain the established strict/inclusive distinction. */
    int8_t zero = 0;
    dl::TensorBase tensor{dl::DATA_TYPE_INT8, -4, &zero};
    assert(score_limit(&tensor, 0.5f, false) == 0);
    assert(!score_passes(&tensor, 0, 0.5f, false, false, 0));
    assert(score_passes(&tensor, 0, 0.5f, false, true, 0));
    /* Quantized Pico square confidence can exceed one. The public result
     * still promises a probability in [0,1]; preserve category and clipping. */
    evl_candidate candidate{};
    candidate.box[0] = -3; candidate.box[1] = -2;
    candidate.box[2] = 40; candidate.box[3] = 50;
    candidate.category = 7;
    esp_vision_libs_image_view_t image{};
    image.width = 10; image.height = 8;
    candidate.score = std::sqrt(127.0f / 64.0f);
    assert(candidate.score > 1.0f);
    const auto high = evl_detection(candidate, &image);
    assert(high.score == 1.0f && high.class_id == 7);
    assert(high.box.x == 0 && high.box.y == 0 && high.box.width == 10 && high.box.height == 8);
    candidate.score = -0.25f;
    assert(evl_detection(candidate, &image).score == 0.0f);
    candidate.score = 0.75f;
    assert(evl_detection(candidate, &image).score == 0.75f);
    puts("VISION_LIBS_S2_SCORE_ENDPOINT_PASS");
}
