/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "feature_allocator.h"
#include "esp_vision_libs/task/blob.h"
#include "esp_vision_libs/task/geometry.h"
#include "esp_vision_libs/task/tag.h"
#include "esp_vision_libs/task/template.h"
#include "esp_vision_libs/task/barcode.h"
#include "image_features_backend.h"
#include "validation_image.h"
#include <limits.h>
static esp_vision_libs_status_t find_lines(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_lines_config_t *config,
    esp_vision_libs_line_buffer_t *out,
    evl_feature_reservation_t *reservation)
{
    if (!(context &&
            evl_api_image(image) &&
            evl_api_roi(roi, image->width, image->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            out &&
            evl_api_output(out, sizeof(*out), out->items, out->capacity, sizeof(*out->items)) &&
            config->x_stride >= 1 &&
            config->y_stride >= 1 &&
            config->theta_margin <= 180 &&
            config->max_results >= 1)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (image && evl_api_overlap(out, sizeof(*out), image, sizeof(*image))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (roi && evl_api_overlap(out, sizeof(*out), roi, sizeof(*roi))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config && evl_api_overlap(out, sizeof(*out), config, sizeof(*config))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_imlib_feature_run_reserved(context, FEATURE_LINES, image, roi, config, sizeof(*config), out, NULL, reservation);
}

esp_vision_libs_status_t esp_vision_libs_find_lines(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_lines_config_t *config,
    esp_vision_libs_line_buffer_t *out)
{
    return find_lines(context, image, roi, config, out, NULL);
}

esp_vision_libs_status_t esp_vision_libs_find_lines_with_allocator(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_lines_config_t *config,
    bool legacy_axis_angles,
    const esp_vision_libs_result_allocator_t *allocator,
    esp_vision_libs_line_buffer_t *out)
{
    if (!evl_feature_descriptor_valid(out, sizeof(*out), _Alignof(esp_vision_libs_line_buffer_t)) ||
            out->items || out->capacity || out->count || out->required_count ||
            !evl_feature_allocator_valid(allocator, out, sizeof(*out), NULL)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    evl_public_feature_storage_t storage = {
        context, image, roi, config, sizeof(*config), out, sizeof(*out),
        NULL, allocator, _Alignof(esp_vision_libs_line_t), {0}
    };
    evl_feature_reservation_t reservation = {0};
    reservation.allocate = evl_feature_allocate_public;
    reservation.user = &storage;
    reservation.legacy_line_axes = legacy_axis_angles;
    const esp_vision_libs_status_t status = find_lines(context, image, roi, config, out, &reservation);
    if (status == ESP_VISION_LIBS_OK) {
        out->items = reservation.items;
        out->capacity = storage.buffers.items_capacity_bytes / sizeof(*out->items);
    }
    return status;
}

static esp_vision_libs_status_t find_line_segments(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_line_segments_config_t *config,
    esp_vision_libs_line_buffer_t *out,
    evl_feature_reservation_t *reservation)
{
    if (!(context &&
            evl_api_image(image) &&
            evl_api_roi(roi, image->width, image->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            out &&
            evl_api_output(out, sizeof(*out), out->items, out->capacity, sizeof(*out->items)) &&
            config->max_theta_diff <= 180 &&
            config->max_results >= 1)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (image && evl_api_overlap(out, sizeof(*out), image, sizeof(*image))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (roi && evl_api_overlap(out, sizeof(*out), roi, sizeof(*roi))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config && evl_api_overlap(out, sizeof(*out), config, sizeof(*config))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_imlib_feature_run_reserved(context, FEATURE_SEGMENTS, image, roi, config, sizeof(*config), out, NULL, reservation);
}

esp_vision_libs_status_t esp_vision_libs_find_line_segments(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_line_segments_config_t *config,
    esp_vision_libs_line_buffer_t *out)
{
    return find_line_segments(context, image, roi, config, out, NULL);
}

esp_vision_libs_status_t esp_vision_libs_find_line_segments_with_allocator(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_line_segments_config_t *config,
    bool legacy_axis_gradients,
    const esp_vision_libs_result_allocator_t *allocator,
    esp_vision_libs_line_buffer_t *out)
{
    if (!evl_feature_descriptor_valid(out, sizeof(*out), _Alignof(esp_vision_libs_line_buffer_t)) ||
            out->items || out->capacity || out->count || out->required_count ||
            !evl_feature_allocator_valid(allocator, out, sizeof(*out), NULL)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    evl_public_feature_storage_t storage = {
        context, image, roi, config, sizeof(*config), out, sizeof(*out),
        NULL, allocator, _Alignof(esp_vision_libs_line_t), {0}
    };
    evl_feature_reservation_t reservation = {0};
    reservation.allocate = evl_feature_allocate_public;
    reservation.user = &storage;
    reservation.legacy_line_axes = legacy_axis_gradients;
    const esp_vision_libs_status_t status = find_line_segments(context, image, roi, config, out, &reservation);
    if (status == ESP_VISION_LIBS_OK) {
        out->items = reservation.items;
        out->capacity = storage.buffers.items_capacity_bytes / sizeof(*out->items);
    }
    return status;
}

static esp_vision_libs_status_t find_circles(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_circles_config_t *config,
    esp_vision_libs_circle_buffer_t *out,
    evl_feature_reservation_t *reservation)
{
    if (!(context &&
            evl_api_image(image) &&
            evl_api_roi(roi, image->width, image->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            out &&
            evl_api_output(out, sizeof(*out), out->items, out->capacity, sizeof(*out->items)) &&
            config->x_stride >= 1 &&
            config->y_stride >= 1 &&
            config->r_step >= 1 &&
            config->r_min >= 2 &&
            config->r_min <= config->r_max &&
            config->max_results >= 1 &&
            config->r_max <= (roi ? (uint32_t)roi->width : image->width) / 2 &&
            config->r_max <= (roi ? (uint32_t)roi->height : image->height) / 2)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (image && evl_api_overlap(out, sizeof(*out), image, sizeof(*image))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (roi && evl_api_overlap(out, sizeof(*out), roi, sizeof(*roi))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config && evl_api_overlap(out, sizeof(*out), config, sizeof(*config))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_imlib_feature_run_reserved(context, FEATURE_CIRCLES, image, roi, config, sizeof(*config), out, NULL, reservation);
}

esp_vision_libs_status_t esp_vision_libs_find_circles(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_circles_config_t *config,
    esp_vision_libs_circle_buffer_t *out)
{
    return find_circles(context, image, roi, config, out, NULL);
}

esp_vision_libs_status_t esp_vision_libs_find_circles_with_allocator(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_circles_config_t *config,
    const esp_vision_libs_result_allocator_t *allocator,
    esp_vision_libs_circle_buffer_t *out)
{
    if (!evl_feature_descriptor_valid(out, sizeof(*out), _Alignof(esp_vision_libs_circle_buffer_t)) ||
            out->items || out->capacity || out->count || out->required_count ||
            !evl_feature_allocator_valid(allocator, out, sizeof(*out), NULL)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    evl_public_feature_storage_t storage = {
        context, image, roi, config, sizeof(*config), out, sizeof(*out),
        NULL, allocator, _Alignof(esp_vision_libs_circle_t), {0}
    };
    evl_feature_reservation_t reservation = {0};
    reservation.allocate = evl_feature_allocate_public;
    reservation.user = &storage;
    const esp_vision_libs_status_t status = find_circles(context, image, roi, config, out, &reservation);
    if (status == ESP_VISION_LIBS_OK) {
        out->items = reservation.items;
        out->capacity = storage.buffers.items_capacity_bytes / sizeof(*out->items);
    }
    return status;
}

static esp_vision_libs_status_t find_rectangles(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_rectangles_config_t *config,
    esp_vision_libs_rectangle_buffer_t *out,
    evl_feature_reservation_t *reservation)
{
    if (!(context &&
            evl_api_image(image) &&
            evl_api_roi(roi, image->width, image->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            out &&
            evl_api_output(out, sizeof(*out), out->items, out->capacity, sizeof(*out->items)) &&
            config->max_results >= 1)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (image && evl_api_overlap(out, sizeof(*out), image, sizeof(*image))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (roi && evl_api_overlap(out, sizeof(*out), roi, sizeof(*roi))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config && evl_api_overlap(out, sizeof(*out), config, sizeof(*config))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_imlib_feature_run_reserved(context, FEATURE_RECTANGLES, image, roi, config, sizeof(*config), out, NULL, reservation);
}

esp_vision_libs_status_t esp_vision_libs_find_rectangles(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_rectangles_config_t *config,
    esp_vision_libs_rectangle_buffer_t *out)
{
    return find_rectangles(context, image, roi, config, out, NULL);
}

esp_vision_libs_status_t esp_vision_libs_find_rectangles_with_allocator(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_rectangles_config_t *config,
    bool strict_local_peaks,
    const esp_vision_libs_result_allocator_t *allocator,
    esp_vision_libs_rectangle_buffer_t *out)
{
    if (!evl_feature_descriptor_valid(out, sizeof(*out), _Alignof(esp_vision_libs_rectangle_buffer_t)) ||
            out->items || out->capacity || out->count || out->required_count ||
            !evl_feature_allocator_valid(allocator, out, sizeof(*out), NULL)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    evl_public_feature_storage_t storage = {
        context, image, roi, config, sizeof(*config), out, sizeof(*out),
        NULL, allocator, _Alignof(esp_vision_libs_rectangle_t), {0}
    };
    evl_feature_reservation_t reservation = {0};
    reservation.allocate = evl_feature_allocate_public;
    reservation.user = &storage;
    reservation.legacy_quad_peaks = strict_local_peaks;
    const esp_vision_libs_status_t status = find_rectangles(context, image, roi, config, out, &reservation);
    if (status == ESP_VISION_LIBS_OK) {
        out->items = reservation.items;
        out->capacity = storage.buffers.items_capacity_bytes / sizeof(*out->items);
    }
    return status;
}

static esp_vision_libs_status_t find_qrcodes(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_codes_config_t *config,
    esp_vision_libs_qrcode_buffer_t *out,
    esp_vision_libs_bytes_buffer_t *payload,
    evl_feature_reservation_t *reservation)
{
    if (!(context &&
            evl_api_image(image) &&
            evl_api_roi(roi, image->width, image->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            out &&
            evl_api_output(out, sizeof(*out), out->items, out->capacity, sizeof(*out->items)) &&
            payload &&
            evl_api_output(payload, sizeof(*payload), payload->data, payload->capacity_bytes, 1) &&
            config->max_results >= 1 &&
            config->max_payload_bytes >= 1)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (image && evl_api_overlap(out, sizeof(*out), image, sizeof(*image))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (roi && evl_api_overlap(out, sizeof(*out), roi, sizeof(*roi))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config && evl_api_overlap(out, sizeof(*out), config, sizeof(*config))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (image && evl_api_overlap(payload, sizeof(*payload), image, sizeof(*image))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (roi && evl_api_overlap(payload, sizeof(*payload), roi, sizeof(*roi))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config && evl_api_overlap(payload, sizeof(*payload), config, sizeof(*config))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(payload, sizeof(*payload), image->data, image->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), payload, sizeof(*payload))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), payload->data, payload->capacity_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out->items, out->capacity * sizeof(*out->items), payload, sizeof(*payload))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out->items, out->capacity * sizeof(*out->items), payload->data, payload->capacity_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_imlib_feature_run_reserved(context, FEATURE_QR, image, roi, config, sizeof(*config), out, payload, reservation);
}

esp_vision_libs_status_t esp_vision_libs_find_qrcodes(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_codes_config_t *config,
    esp_vision_libs_qrcode_buffer_t *out,
    esp_vision_libs_bytes_buffer_t *payload)
{
    return find_qrcodes(context, image, roi, config, out, payload, NULL);
}

esp_vision_libs_status_t esp_vision_libs_find_qrcodes_with_allocator(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_codes_config_t *config,
    const esp_vision_libs_result_allocator_t *allocator,
    esp_vision_libs_qrcode_buffer_t *out,
    esp_vision_libs_bytes_buffer_t *payload)
{
    if (!evl_feature_descriptor_valid(out, sizeof(*out), _Alignof(esp_vision_libs_qrcode_buffer_t)) ||
            out->items || out->capacity || out->count || out->required_count ||
            !evl_feature_descriptor_valid(payload, sizeof(*payload), _Alignof(esp_vision_libs_bytes_buffer_t)) ||
            payload->data || payload->capacity_bytes || payload->size_bytes || payload->required_bytes ||
            !evl_feature_allocator_valid(allocator, out, sizeof(*out), payload)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    evl_public_feature_storage_t storage = {
        context, image, roi, config, sizeof(*config), out, sizeof(*out),
        payload, allocator, _Alignof(esp_vision_libs_qrcode_t), {0}
    };
    evl_feature_reservation_t reservation = {0};
    reservation.allocate = evl_feature_allocate_public;
    reservation.user = &storage;
    const esp_vision_libs_status_t status = find_qrcodes(context, image, roi, config, out, payload, &reservation);
    if (status == ESP_VISION_LIBS_OK) {
        out->items = reservation.items;
        out->capacity = storage.buffers.items_capacity_bytes / sizeof(*out->items);
        payload->data = reservation.payload;
        payload->capacity_bytes = storage.buffers.payload_capacity_bytes;
    }
    return status;
}

static esp_vision_libs_status_t find_apriltags(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_apriltags_config_t *config,
    esp_vision_libs_apriltag_buffer_t *out,
    evl_feature_reservation_t *reservation)
{
    if (!(context &&
            evl_api_image(image) &&
            evl_api_roi(roi, image->width, image->height) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            out &&
            evl_api_output(out, sizeof(*out), out->items, out->capacity, sizeof(*out->items)) &&
            config->families && !(config->families & ~63U) &&
            config->max_results >= 1 &&
            isfinite(config->cx) &&
            isfinite(config->cy) &&
            (config->estimate_pose ? evl_api_positive(config->fx) && evl_api_positive(config->fy) : config->fx == 0 && config->fy == 0 && config->cx == 0 && config->cy == 0))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (image && evl_api_overlap(out, sizeof(*out), image, sizeof(*image))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (roi && evl_api_overlap(out, sizeof(*out), roi, sizeof(*roi))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config && evl_api_overlap(out, sizeof(*out), config, sizeof(*config))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_imlib_feature_run_reserved(context, FEATURE_TAGS, image, roi, config, sizeof(*config), out, NULL, reservation);
}

esp_vision_libs_status_t esp_vision_libs_find_apriltags(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_apriltags_config_t *config,
    esp_vision_libs_apriltag_buffer_t *out)
{
    return find_apriltags(context, image, roi, config, out, NULL);
}

esp_vision_libs_status_t esp_vision_libs_find_apriltags_with_allocator(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_apriltags_config_t *config,
    const esp_vision_libs_result_allocator_t *allocator,
    esp_vision_libs_apriltag_buffer_t *out)
{
    if (!evl_feature_descriptor_valid(out, sizeof(*out), _Alignof(esp_vision_libs_apriltag_buffer_t)) ||
            out->items || out->capacity || out->count || out->required_count ||
            !evl_feature_allocator_valid(allocator, out, sizeof(*out), NULL)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    evl_public_feature_storage_t storage = {
        context, image, roi, config, sizeof(*config), out, sizeof(*out),
        NULL, allocator, _Alignof(esp_vision_libs_apriltag_t), {0}
    };
    evl_feature_reservation_t reservation = {0};
    reservation.allocate = evl_feature_allocate_public;
    reservation.user = &storage;
    const esp_vision_libs_status_t status = find_apriltags(context, image, roi, config, out, &reservation);
    if (status == ESP_VISION_LIBS_OK) {
        out->items = reservation.items;
        out->capacity = storage.buffers.items_capacity_bytes / sizeof(*out->items);
    }
    return status;
}

esp_vision_libs_status_t esp_vision_libs_find_eye(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    esp_vision_libs_eye_result_t *out)
{
    if (!(context &&
            evl_api_image(image) &&
            evl_api_roi(roi, image->width, image->height) &&
            evl_api_array(out, 1, sizeof(*out)) &&
            roi)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (image && evl_api_overlap(out, sizeof(*out), image, sizeof(*image))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (roi && evl_api_overlap(out, sizeof(*out), roi, sizeof(*roi))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_imlib_feature_run(context, FEATURE_EYE, image, roi, NULL, 0, out, NULL, NULL);
}
