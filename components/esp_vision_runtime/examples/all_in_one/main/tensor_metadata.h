/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "esp_vision_runtime_types.h"
struct native_tensor_spec {
    size_t count, bytes;
    esp_vision_tensor_view_t views[8];
};
bool native_read_tensor_spec(const char *path, native_tensor_spec *spec);
void native_fill_tensor_zero(const native_tensor_spec &spec, void *data);
