/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef ESP_VISION_LIBS_MODEL_VALIDATION_H
#define ESP_VISION_LIBS_MODEL_VALIDATION_H
#include "validation_core.h"
#include <string.h>
#include "esp_vision_libs/model/model.h"

#if ESP_VISION_LIBS_HAS_INFERENCE
static inline bool evl_api_asset(const esp_vision_libs_asset_source_t *a)
{
    if (!a || !evl_api_enum(a->kind, ESP_VISION_LIBS_MEMORY_BORROW)) {
        return false;
    }
    if (a->kind == ESP_VISION_LIBS_FILE) {
        return a->path && a->path[0] && !a->data && !a->size_bytes;
    }
    return !a->path && a->size_bytes && evl_api_array(a->data, a->size_bytes, 1);
}
static inline bool evl_api_model_config(const esp_vision_libs_model_config_t *c)
{
    return evl_api_array(c, 1, sizeof(*c)) && evl_api_enum(c->backend, ESP_VISION_LIBS_TFLITE) &&
           c->arena_limit_bytes && evl_api_asset(&c->weights) &&
           (!c->labels || (evl_api_array(c->labels, 1, sizeof(*c->labels)) && evl_api_asset(c->labels)));
}
/* Reject handle storage inside an input asset; source bytes remain caller-owned. */
static inline bool evl_api_handle_asset_alias(const void *out, size_t size,
                                              const esp_vision_libs_asset_source_t *asset)
{
    if (evl_api_overlap(out, size, asset, sizeof(*asset))) {
        return true;
    }
    if (asset->kind == ESP_VISION_LIBS_FILE) {
        if (asset->path && evl_api_array(asset->path, 1, 1)) {
            size_t bytes = strlen(asset->path) + 1;
            return evl_api_array(asset->path, bytes, 1) && evl_api_overlap(out, size, asset->path, bytes);
        }
        return false;
    }
    return evl_api_array(asset->data, asset->size_bytes, 1) &&
           evl_api_overlap(out, size, asset->data, asset->size_bytes);
}
#endif
#endif /* ESP_VISION_LIBS_MODEL_VALIDATION_H */
