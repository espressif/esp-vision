/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "feature_allocator.h"
#include "barcode_backend.hpp"
#include "evl_resource.h"
#include "validation_core.h"

namespace {
struct Range {
    const void *data;
    size_t bytes;
};
bool overlaps(Range a, Range b)
{
    return evl_api_overlap(a.data, a.bytes, b.data, b.bytes);
}
}

static esp_vision_libs_status_t find_barcodes(
    esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_codes_config_t *config,
    esp_vision_libs_barcode_buffer_t *out, esp_vision_libs_bytes_buffer_t *payload,
    evl_feature_reservation_t *reservation)
{
    if (!context || !evl_api_image(image) || !evl_api_roi(roi, image->width, image->height) ||
            !evl_api_array(config, 1, sizeof(*config)) || !config->max_results || !config->max_payload_bytes ||
            !evl_api_array(out, 1, sizeof(*out)) || !evl_api_array(payload, 1, sizeof(*payload)) ||
            evl_context_overlaps_self(context, out, sizeof(*out)) ||
            evl_context_overlaps_self(context, payload, sizeof(*payload)) ||
            !evl_api_output(out, sizeof(*out), out->items, out->capacity, sizeof(*out->items)) ||
            !evl_api_output(payload, sizeof(*payload), payload->data, payload->capacity_bytes, 1)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const Range inputs[] = {{image, sizeof(*image)}, {image->data, image->size_bytes},
        {roi, roi ? sizeof(*roi) : 0}, {config, sizeof(*config)}
    };
    const Range outputs[] = {{out, sizeof(*out)}, {out->items, out->capacity * sizeof(*out->items)},
        {payload, sizeof(*payload)}, {payload->data, payload->capacity_bytes}
    };
    for (size_t i = 0; i < 4; ++i) {
        for (const auto &input : inputs) {
            if (overlaps(outputs[i], input)) {
                return ESP_VISION_LIBS_INVALID_ARGUMENT;
            }
        }
        for (size_t j = i + 1; j < 4; ++j) {
            if (overlaps(outputs[i], outputs[j])) {
                return ESP_VISION_LIBS_INVALID_ARGUMENT;
            }
        }
    }
    for (const auto &output : outputs) {
        if (evl_context_overlaps_self(context, output.data, output.bytes)) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    if (image->format != ESP_VISION_LIBS_GRAY8 && image->format != ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (reservation && (!reservation->allocate || out->capacity || payload->capacity_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    auto status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    for (const auto &output : outputs) {
        if (evl_context_overlaps(context, output.data, output.bytes)) {
            evl_context_leave(context);
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    const auto mark = evl_workspace_mark(context);
    const auto area = roi ? *roi : esp_vision_libs_rect_t{0, 0, static_cast<int32_t>(image->width), static_cast<int32_t>(image->height)};
    status = evl_zxing_read_barcodes(context, image, area, config, out, payload, reservation);
    const auto restored = evl_workspace_restore(context, mark);
    evl_context_leave(context);
    return restored == ESP_VISION_LIBS_OK ? status : restored;
}

esp_vision_libs_status_t esp_vision_libs_find_barcodes(
    esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_codes_config_t *config,
    esp_vision_libs_barcode_buffer_t *out, esp_vision_libs_bytes_buffer_t *payload)
{
    return find_barcodes(context, image, roi, config, out, payload, nullptr);
}

esp_vision_libs_status_t esp_vision_libs_find_barcodes_with_allocator(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_codes_config_t *config,
    const esp_vision_libs_result_allocator_t *allocator,
    esp_vision_libs_barcode_buffer_t *out,
    esp_vision_libs_bytes_buffer_t *payload)
{
    if (!evl_feature_descriptor_valid(out, sizeof(*out), alignof(esp_vision_libs_barcode_buffer_t)) ||
            out->items || out->capacity || out->count || out->required_count ||
            !evl_feature_descriptor_valid(payload, sizeof(*payload), alignof(esp_vision_libs_bytes_buffer_t)) ||
            payload->data || payload->capacity_bytes || payload->size_bytes || payload->required_bytes ||
            !evl_feature_allocator_valid(allocator, out, sizeof(*out), payload)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    evl_public_feature_storage_t storage = {
        context, image, roi, config, sizeof(*config), out, sizeof(*out),
        payload, allocator, alignof(esp_vision_libs_barcode_t), {}
    };
    evl_feature_reservation_t reservation = {};
    reservation.allocate = evl_feature_allocate_public;
    reservation.user = &storage;
    const auto status = find_barcodes(context, image, roi, config, out, payload, &reservation);
    if (status == ESP_VISION_LIBS_OK) {
        out->items = static_cast<esp_vision_libs_barcode_t *>(reservation.items);
        out->capacity = storage.buffers.items_capacity_bytes / sizeof(*out->items);
        payload->data = reservation.payload;
        payload->capacity_bytes = storage.buffers.payload_capacity_bytes;
    } else if (status != ESP_VISION_LIBS_BUFFER_TOO_SMALL) {
        out->required_count = 0;
        payload->required_bytes = 0;
    }
    return status;
}
