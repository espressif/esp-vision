/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "model_internal.hpp"
#include <map>
#include <string>

extern unsigned tracker_test_graphs;
namespace dl {
struct memory_usage {
    size_t internal = 0, psram = 0;
};
class Model {
public:
    Model()
    {
        ++tracker_test_graphs;
    }
    ~Model()
    {
        --tracker_test_graphs;
    }
    std::map<std::string, memory_usage> get_memory_info() const
    {
        return {{"variable", {32, 96}}};
    }
};
}
esp_vision_libs_status_t evl_espdl_graph(const evl_asset &, size_t, dl::Model **,
                                         size_t * = nullptr, size_t * = nullptr);
