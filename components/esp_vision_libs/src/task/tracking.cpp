/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "tracking_backend.hpp"
#include "model_validation.h"
#include "evl_resource.h"
#include "validation_core.h"

static bool deferred_template(const esp_vision_libs_asset_source_t &source)
{
    return source.kind == ESP_VISION_LIBS_MEMORY_BORROW && !source.path && !source.data && !source.size_bytes;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_tracker_create(esp_vision_libs_context_t context,
                                                                   const esp_vision_libs_tracker_config_t *config, esp_vision_libs_tracker_t *out)
{
    if (!evl_api_array(out, 1, sizeof(*out)) || evl_context_overlaps_self(context, out, sizeof(*out)) ||
            (config && evl_api_overlap(out, sizeof(*out), config, sizeof(*config)))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_array(config, 1, sizeof(*config)) &&
            (evl_api_handle_asset_alias(out, sizeof(*out), &config->template_model) ||
             evl_api_handle_asset_alias(out, sizeof(*out), &config->search_model) ||
             evl_api_handle_asset_alias(out, sizeof(*out), &config->head_model))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (*out || !context || !evl_api_array(config, 1, sizeof(*config)) || config->algorithm != ESP_VISION_LIBS_TRACKER_NANOTRACK || !config->arena_limit_bytes ||
            (!deferred_template(config->template_model) && !evl_api_asset(&config->template_model)) || !evl_api_asset(&config->search_model) || !evl_api_asset(&config->head_model)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const esp_vision_libs_asset_source_t *sources[] = {&config->template_model, &config->search_model, &config->head_model};
    for (const auto *source : sources) {
        if (source->kind == ESP_VISION_LIBS_MEMORY_BORROW && reinterpret_cast<uintptr_t>(source->data) % 16) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    return evl_tracker_backend_create(context, config, out);
}
extern "C" esp_vision_libs_status_t esp_vision_libs_tracker_init(esp_vision_libs_tracker_t t,
                                                                 const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi)
{
    if (!t || !evl_api_image(image) || !evl_api_array(roi, 1, sizeof(*roi)) || !evl_api_roi(roi, image->width, image->height) || roi->width < 10 || roi->height < 10) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_tracker_backend_init(t, image, roi);
}
extern "C" esp_vision_libs_status_t esp_vision_libs_tracker_init_with_template(esp_vision_libs_tracker_t t,
                                                                               const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi,
                                                                               const esp_vision_libs_asset_source_t *source)
{
    return esp_vision_libs_tracker_init_with_template_limit(t, image, roi, source, SIZE_MAX);
}

extern "C" esp_vision_libs_status_t esp_vision_libs_tracker_init_with_template_limit(
    esp_vision_libs_tracker_t t, const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_asset_source_t *source,
    size_t template_arena_limit_bytes)
{
    if (!t || !evl_api_image(image) || !evl_api_array(roi, 1, sizeof(*roi)) || !evl_api_roi(roi, image->width, image->height) || roi->width < 10 || roi->height < 10 ||
            !evl_api_array(source, 1, sizeof(*source)) || !evl_api_asset(source) ||
            (source->kind == ESP_VISION_LIBS_MEMORY_BORROW && reinterpret_cast<uintptr_t>(source->data) % 16)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_tracker_backend_init(t, image, roi, source, template_arena_limit_bytes);
}
extern "C" esp_vision_libs_status_t esp_vision_libs_tracker_update(esp_vision_libs_tracker_t t,
                                                                   const esp_vision_libs_image_view_t *image, const esp_vision_libs_track_config_t *config, esp_vision_libs_track_result_t *out)
{
    if (!t || !evl_api_image(image) || !evl_api_array(config, 1, sizeof(*config)) || !evl_api_unit(config->score_threshold) || !evl_api_array(out, 1, sizeof(*out)) ||
            evl_api_overlap(out, sizeof(*out), image, sizeof(*image)) || evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes) ||
            evl_api_overlap(out, sizeof(*out), config, sizeof(*config))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_tracker_backend_update(t, image, config, out);
}
extern "C" esp_vision_libs_status_t esp_vision_libs_tracker_destroy(esp_vision_libs_tracker_t *handle)
{
    if (!evl_api_array(handle, 1, sizeof(*handle)) || !*handle) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_tracker_backend_destroy(handle);
}
