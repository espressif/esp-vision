/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "model_internal.hpp"
#include "dl_model_base.hpp"

namespace espdl {
struct Model;
}

class evl_espdl_backend final : public evl_model_backend {
public:
    dl::Model *graph = nullptr;
    struct module_name {
        const char *name, *type;
    };
    esp_vision_libs_context_t context = nullptr;
    module_name *module_names = nullptr;
    int32_t *tensor_dimensions = nullptr;
    size_t module_count = 0;
    size_t load_internal = 0, load_psram = 0;
    uint64_t elapsed = 0;
    bool ran = false;
    ~evl_espdl_backend() override;
    bool aliases(const void *, size_t) const override;
    esp_vision_libs_status_t initialize(esp_vision_libs_model_t model) override;
    esp_vision_libs_status_t run(esp_vision_libs_execution_mode_t mode) override;
    esp_vision_libs_status_t profile(esp_vision_libs_model_profile_t *, esp_vision_libs_module_profile_buffer_t *) override;
};
esp_vision_libs_status_t evl_espdl_graph(const evl_asset &weights, size_t arena_limit, dl::Model **out, size_t *internal = nullptr, size_t *psram = nullptr, const espdl::Model **schema = nullptr);
