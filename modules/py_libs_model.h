/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#include "py/obj.h"
#include "py/nlr.h"
#include "esp_vision_libs/model/model.h"
#include "esp_vision_libs/task/tracking.h"
typedef struct py_libs_owner {
    struct py_libs_owner *next;
    esp_vision_libs_context_t context;
    esp_vision_libs_model_t model;
    esp_vision_libs_tracker_t tracker;
    uint8_t *assets[3];
    size_t asset_sizes[3];
    uint8_t *pose_storage;
    size_t pose_capacity;
} py_libs_owner_t;
typedef struct {
    nlr_jump_callback_node_t callback;
    py_libs_owner_t **owner;
} py_libs_owner_guard_t;
py_libs_owner_t *py_libs_owner_new(size_t workspace_bytes);
esp_vision_libs_status_t py_libs_owner_close(py_libs_owner_t **owner);
void py_libs_owner_guard(py_libs_owner_guard_t *guard, py_libs_owner_t **owner);
esp_vision_libs_asset_source_t py_libs_owner_asset(py_libs_owner_t *owner, size_t slot, const char *path);
size_t py_libs_model_arena_available(void);
void py_libs_model_check_psram(void);
void py_libs_owner_load(py_libs_owner_t *owner, esp_vision_libs_backend_t backend);
void py_libs_owner_active(const py_libs_owner_t *owner);
void py_libs_models_reset(void);
#ifdef __cplusplus
}
#endif
