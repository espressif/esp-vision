/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "espdl_backend.hpp"

enum { ESP_OK = 0, ESP_ERR_INVALID_ARG = 1 };
struct esp_vision_image_view_t {
    int width, height;
    uint8_t *pixels;
    bool grayscale;
};
namespace esp_vision {
namespace nanotrack {
struct Box {
    float x, y, w, h, score;
};
}
class NanoTrack {
    bool initialized = false;
public:
    NanoTrack(dl::Model *, dl::Model *) {}
    bool valid() const
    {
        return true;
    }
    bool ready() const
    {
        return initialized;
    }
    int init(const esp_vision_image_view_t *, const esp_vision_libs_rect_t &, dl::Model *)
    {
        initialized = true;
        return ESP_OK;
    }
    int track(const esp_vision_image_view_t *, float, nanotrack::Box &box, bool &found)
    {
        box = {1, 2, 3, 4, 0.75f};
        found = true;
        return ESP_OK;
    }
};
}
