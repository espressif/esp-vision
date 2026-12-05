/* Frozen test oracle from platform/nanotrack.hpp at a88c685c3516481e313b4fc0942286d787ba843c.
 * Only namespace/type/header-guard names were changed to isolate the old backend. */
/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "esp_err.h"
#include "nanotrack_math.hpp"
#include "nanotrack_preprocess.hpp"
#include "vision_image.h"

namespace dl {
class Model;
class TensorBase;
}

namespace s2_legacy_esp_vision {

// Model ownership stays with the binding. Template model is needed only by init().
class NanoTrack {
public:
    NanoTrack(dl::Model *search, dl::Model *head);
    bool valid() const
    {
        return m_valid;
    }
    bool ready() const
    {
        return m_ready;
    }
    esp_err_t init(const s2_legacy_image_view_t *image, const s2_legacy_image_rect_t &roi, dl::Model *model);
    esp_err_t track(const s2_legacy_image_view_t *image, float threshold, nanotrack::Box &box, bool &found);

private:
    dl::Model *m_search;
    dl::Model *m_head;
    dl::TensorBase *m_search_input;
    dl::TensorBase *m_search_output;
    dl::TensorBase *m_head_template;
    dl::TensorBase *m_head_search;
    dl::TensorBase *m_cls;
    dl::TensorBase *m_loc;
    bool m_valid = false;
    bool m_ready = false;
    int m_width = 0;
    int m_height = 0;
    nanotrack::State m_state = {};
    float m_padding[3] = {};
    float m_window[256];
    int8_t m_template[8 * 8 * 48];
    nanotrack::SampleAxis m_sample_axis[255];

    void pixel(const s2_legacy_image_view_t *image, int x, int y, float *bgr) const;
    void preprocess(const s2_legacy_image_view_t *image, dl::TensorBase *input, int size, float side);
};

} // namespace s2_legacy_esp_vision
