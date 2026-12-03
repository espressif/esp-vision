/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "preprocess_shared.hpp"

#if ESP_VISION_LIBS_HAS_ESPDL
esp_vision_libs_status_t evl_espdl_preprocess(esp_vision_libs_model_t model, const esp_vision_libs_image_view_t *image);
#endif

struct evl_generic_preprocess_ops {
    static bool fast(esp_vision_libs_model_t, const esp_vision_libs_image_view_t *, int, int, int, const esp_vision_libs_rect_t &)
    {
        return false;
    }
    static int round(float value)
    {
        return int(std::round(value));
    }
};

esp_vision_libs_status_t evl_model_backend::image(esp_vision_libs_model_t model, const esp_vision_libs_image_view_t *image)
{
#if ESP_VISION_LIBS_HAS_ESPDL
    if (model->info.backend == ESP_VISION_LIBS_ESPDL) {
        return evl_espdl_preprocess(model, image);
    }
#endif
    return evl_preprocess_image<evl_generic_preprocess_ops>(model, image);
}
