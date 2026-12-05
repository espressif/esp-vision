/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include "esp_vision_libs/task/result_allocator.h"
#include "evl_resource.h"
#include "validation_core.h"

typedef struct {
    esp_vision_libs_context_t context;
    const esp_vision_libs_image_view_t *image;
    const esp_vision_libs_rect_t *roi;
    const void *config;
    size_t config_bytes;
    const void *out;
    size_t out_bytes;
    const esp_vision_libs_bytes_buffer_t *payload;
    const esp_vision_libs_result_allocator_t *allocator;
    size_t item_alignment;
    esp_vision_libs_result_storage_t buffers;
} evl_public_feature_storage_t;

typedef struct {
    const void *data;
    size_t bytes;
} evl_feature_span_t;

static inline bool evl_feature_descriptor_valid(const void *descriptor, size_t bytes, size_t alignment)
{
    return evl_api_array(descriptor, 1, bytes) && (uintptr_t)descriptor % alignment == 0;
}

static inline bool evl_feature_allocator_valid(const esp_vision_libs_result_allocator_t *allocator,
                                               const void *out, size_t out_bytes,
                                               const esp_vision_libs_bytes_buffer_t *payload)
{
#ifdef __cplusplus
    const size_t alignment = alignof(esp_vision_libs_result_allocator_t);
#else
    const size_t alignment = _Alignof(esp_vision_libs_result_allocator_t);
#endif
    return evl_feature_descriptor_valid(allocator, sizeof(*allocator), alignment) &&
           !evl_api_overlap(allocator, sizeof(*allocator), out, out_bytes) &&
           !evl_api_overlap(allocator, sizeof(*allocator), payload, payload ? sizeof(*payload) : 0) &&
           allocator->allocate;
}

static inline esp_vision_libs_status_t evl_feature_allocate_public(
    void *opaque, size_t item_bytes, size_t payload_bytes, void **items, uint8_t **payload)
{
    evl_public_feature_storage_t *state = (evl_public_feature_storage_t *)opaque;
    esp_vision_libs_result_storage_t *buffers = &state->buffers;
    const esp_vision_libs_status_t status = state->allocator->allocate(
                                                state->allocator->user, item_bytes, state->item_alignment, payload_bytes, buffers);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (buffers->items_capacity_bytes < item_bytes || buffers->payload_capacity_bytes < payload_bytes) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    if (!evl_api_array(buffers->items, buffers->items_capacity_bytes, 1) ||
            (uintptr_t)buffers->items % state->item_alignment ||
            (!payload_bytes && (buffers->payload || buffers->payload_capacity_bytes)) ||
            !evl_api_array(buffers->payload, buffers->payload_capacity_bytes, 1) ||
            evl_api_overlap(buffers->items, buffers->items_capacity_bytes,
                            buffers->payload, buffers->payload_capacity_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const evl_feature_span_t protected_spans[] = {
        {state->image, sizeof(*state->image)},
        {state->image->data, state->image->size_bytes},
        {state->roi, state->roi ? sizeof(*state->roi) : 0},
        {state->config, state->config_bytes},
        {state->out, state->out_bytes},
        {state->payload, state->payload ? sizeof(*state->payload) : 0},
        {state->allocator, sizeof(*state->allocator)},
        {state, sizeof(*state)},
    };
    for (size_t i = 0; i < sizeof(protected_spans) / sizeof(protected_spans[0]); ++i) {
        if (evl_api_overlap(buffers->items, buffers->items_capacity_bytes,
                            protected_spans[i].data, protected_spans[i].bytes) ||
                evl_api_overlap(buffers->payload, buffers->payload_capacity_bytes,
                                protected_spans[i].data, protected_spans[i].bytes)) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    if (evl_context_overlaps(state->context, buffers->items, buffers->items_capacity_bytes) ||
            evl_context_overlaps(state->context, buffers->payload, buffers->payload_capacity_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *items = buffers->items;
    *payload = buffers->payload;
    return ESP_VISION_LIBS_OK;
}
