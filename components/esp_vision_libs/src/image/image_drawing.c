/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_fill.h"
#include "image_backend.h"
#include "validation_image.h"

#if defined(ESP_VISION_LIBS_USE_PPA_FILL)
#include "evl_ppa.h"
#include "sdkconfig.h"

static esp_vision_libs_status_t EVL_FILL_HOT draw_try_ppa_fill(
    esp_vision_libs_context_t context, esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_rect_t *rect, esp_vision_libs_color_t color,
    const void *config, size_t config_size)
{
    if (image->format != ESP_VISION_LIBS_GRAY8 && image->format != ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (evl_image_readonly_alias(image, config, config_size) ||
            evl_image_readonly_alias(image, rect, sizeof(*rect))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!evl_image_capacity(image)) {
        status = ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    } else if (evl_context_overlaps(context, image->data, image->capacity_bytes)) {
        status = ESP_VISION_LIBS_UNSUPPORTED;
    } else {
        const uint32_t pixel = evl_image_color(image->format, color);
        status = evl_ppa_try_fill(context, image, rect, pixel);
#if CONFIG_IDF_TARGET_ESP32P4
        /* Only UNSUPPORTED guarantees no DMA write. Reuse the checked
         * destination and context instead of starting a second draw. */
        if (status == ESP_VISION_LIBS_UNSUPPORTED) {
            status = evl_image_backend_fill_locked(image, rect, pixel);
        }
#endif
    }
    evl_context_leave(context);
    return status;
}
#endif

esp_vision_libs_status_t esp_vision_libs_draw_clear(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    esp_vision_libs_color_t color,
    const esp_vision_libs_mask_config_t *config)
{
    if (!(context &&
            evl_api_destination(image) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_mask(config->mask, image->width, image->height))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
#if defined(ESP_VISION_LIBS_USE_PPA_FILL)
    if (!config->mask) {
        const esp_vision_libs_status_t status = draw_try_ppa_fill(context, image, NULL, color, config, sizeof(*config));
        if (status != ESP_VISION_LIBS_UNSUPPORTED) {
            return status;
        }
    }
#endif
    draw_request_t request = {.op = DRAW_DRAW_CLEAR, .image = image, .config = config, .geometry = NULL, .geometry_bytes = 0, .count = 0, .position = (esp_vision_libs_point_t){0, 0}, .color = color, .text = (esp_vision_libs_bytes_view_t)
    {
        0
    }
                             };
    return evl_image_backend_draw_run(context, &request, sizeof(*config));
}

esp_vision_libs_status_t esp_vision_libs_draw_line(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_segment_t *line,
    const esp_vision_libs_draw_config_t *config)
{
    if (!(context &&
            evl_api_destination(image) &&
            evl_api_array(line, 1, sizeof(*line)) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            config->thickness >= 1)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    draw_request_t request = {.op = DRAW_DRAW_LINE, .image = image, .config = config, .geometry = line, .geometry_bytes = sizeof(*line), .count = 0, .position = (esp_vision_libs_point_t){0, 0}, .color = (esp_vision_libs_color_t){0, 0, 0}, .text = (esp_vision_libs_bytes_view_t)
    {
        0
    }
                             };
    return evl_image_backend_draw_run(context, &request, sizeof(*config));
}

static bool draw_workspace_query_valid(const esp_vision_libs_image_buffer_t *image, size_t *workspace_bytes)
{
    return evl_api_destination(image) && evl_api_array(workspace_bytes, 1, sizeof(*workspace_bytes)) &&
           (uintptr_t)workspace_bytes % _Alignof(size_t) == 0 &&
           !evl_api_overlap(image, sizeof(*image), workspace_bytes, sizeof(*workspace_bytes)) &&
           !evl_image_readonly_alias(image, workspace_bytes, sizeof(*workspace_bytes));
}

esp_vision_libs_status_t esp_vision_libs_draw_rectangle_workspace(
    const esp_vision_libs_image_buffer_t *image,
    size_t *workspace_bytes)
{
    if (!draw_workspace_query_valid(image, workspace_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_image_backend_rectangle_workspace(image, workspace_bytes);
}

esp_vision_libs_status_t EVL_FILL_HOT esp_vision_libs_draw_rectangle(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_rect_t *rect,
    const esp_vision_libs_draw_config_t *config)
{
    if (!(context &&
            evl_api_destination(image) &&
            evl_api_array(rect, 1, sizeof(*rect)) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            config->thickness >= 1 &&
            rect->width > 0 && rect->height > 0)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
#if defined(ESP_VISION_LIBS_USE_PPA_FILL)
    if (config->fill) {
        const esp_vision_libs_status_t status = draw_try_ppa_fill(context, image, rect, config->color, config, sizeof(*config));
        if (status != ESP_VISION_LIBS_UNSUPPORTED) {
            return status;
        }
    }
#endif
    draw_request_t request = {.op = DRAW_DRAW_RECTANGLE, .image = image, .config = config, .geometry = rect, .geometry_bytes = sizeof(*rect), .count = 0, .position = (esp_vision_libs_point_t){0, 0}, .color = (esp_vision_libs_color_t){0, 0, 0}, .text = (esp_vision_libs_bytes_view_t)
    {
        0
    }
                             };
    return evl_image_backend_draw_run(context, &request, sizeof(*config));
}

esp_vision_libs_status_t esp_vision_libs_draw_circle(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_circle_geometry_t *circle,
    const esp_vision_libs_draw_config_t *config)
{
    if (!(context &&
            evl_api_destination(image) &&
            evl_api_array(circle, 1, sizeof(*circle)) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            config->thickness >= 1 &&
            circle->radius >= 0)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    draw_request_t request = {.op = DRAW_DRAW_CIRCLE, .image = image, .config = config, .geometry = circle, .geometry_bytes = sizeof(*circle), .count = 0, .position = (esp_vision_libs_point_t){0, 0}, .color = (esp_vision_libs_color_t){0, 0, 0}, .text = (esp_vision_libs_bytes_view_t)
    {
        0
    }
                             };
    return evl_image_backend_draw_run(context, &request, sizeof(*config));
}

esp_vision_libs_status_t esp_vision_libs_draw_ellipse(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_ellipse_geometry_t *ellipse,
    const esp_vision_libs_draw_config_t *config)
{
    if (!(context &&
            evl_api_destination(image) &&
            evl_api_array(ellipse, 1, sizeof(*ellipse)) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            config->thickness >= 1 &&
            ellipse->radius_x >= 0 && ellipse->radius_y >= 0 &&
            isfinite(ellipse->rotation_degrees))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    draw_request_t request = {.op = DRAW_DRAW_ELLIPSE, .image = image, .config = config, .geometry = ellipse, .geometry_bytes = sizeof(*ellipse), .count = 0, .position = (esp_vision_libs_point_t){0, 0}, .color = (esp_vision_libs_color_t){0, 0, 0}, .text = (esp_vision_libs_bytes_view_t)
    {
        0
    }
                             };
    return evl_image_backend_draw_run(context, &request, sizeof(*config));
}

esp_vision_libs_status_t esp_vision_libs_draw_text(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    esp_vision_libs_point_t position,
    esp_vision_libs_bytes_view_t text,
    const esp_vision_libs_text_config_t *config)
{
    if (!(context &&
            evl_api_destination(image) &&
            evl_api_array(text.data, text.size_bytes, 1) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            evl_api_positive(config->scale) &&
            config->char_rotation % 90 == 0 &&
            config->string_rotation % 90 == 0)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    (void)position;
    draw_request_t request = {.op = DRAW_DRAW_TEXT, .image = image, .config = config, .geometry = NULL, .geometry_bytes = 0, .count = 0, .position = position, .color = (esp_vision_libs_color_t){0, 0, 0}, .text = text};
    return evl_image_backend_draw_run(context, &request, sizeof(*config));
}

esp_vision_libs_status_t esp_vision_libs_draw_cross(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    esp_vision_libs_point_t center,
    const esp_vision_libs_marker_config_t *config)
{
    if (!(context &&
            evl_api_destination(image) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            config->style.thickness >= 1)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    (void)center;
    draw_request_t request = {.op = DRAW_DRAW_CROSS, .image = image, .config = config, .geometry = NULL, .geometry_bytes = 0, .count = 0, .position = center, .color = (esp_vision_libs_color_t){0, 0, 0}, .text = (esp_vision_libs_bytes_view_t)
    {
        0
    }
                             };
    return evl_image_backend_draw_run(context, &request, sizeof(*config));
}

esp_vision_libs_status_t esp_vision_libs_draw_arrow(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_segment_t *line,
    const esp_vision_libs_marker_config_t *config)
{
    if (!(context &&
            evl_api_destination(image) &&
            evl_api_array(line, 1, sizeof(*line)) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            config->style.thickness >= 1)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    draw_request_t request = {.op = DRAW_DRAW_ARROW, .image = image, .config = config, .geometry = line, .geometry_bytes = sizeof(*line), .count = 0, .position = (esp_vision_libs_point_t){0, 0}, .color = (esp_vision_libs_color_t){0, 0, 0}, .text = (esp_vision_libs_bytes_view_t)
    {
        0
    }
                             };
    return evl_image_backend_draw_run(context, &request, sizeof(*config));
}

esp_vision_libs_status_t esp_vision_libs_draw_polyline(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_point_t *points,
    size_t count,
    const esp_vision_libs_marker_config_t *config)
{
    if (!(context &&
            evl_api_destination(image) &&
            evl_api_array(points, count, sizeof(*points)) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            config->style.thickness >= 1 &&
            count >= 2 &&
            (!config->style.fill || count >= 3))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    draw_request_t request = {.op = DRAW_DRAW_POLYLINE, .image = image, .config = config, .geometry = points, .geometry_bytes = count * sizeof(*points), .count = count, .position = (esp_vision_libs_point_t){0, 0}, .color = (esp_vision_libs_color_t){0, 0, 0}, .text = (esp_vision_libs_bytes_view_t)
    {
        0
    }
                             };
    return evl_image_backend_draw_run(context, &request, sizeof(*config));
}

esp_vision_libs_status_t esp_vision_libs_draw_keypoints(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_draw_keypoint_t *points,
    size_t count,
    const esp_vision_libs_marker_config_t *config)
{
    if (!(context &&
            evl_api_destination(image) &&
            evl_api_array(points, count, sizeof(*points)) &&
            evl_api_array(config, 1, sizeof(*config)) &&
            config->style.thickness >= 1)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!isfinite(points[i].angle_degrees)) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    draw_request_t request = {.op = DRAW_DRAW_KEYPOINTS, .image = image, .config = config, .geometry = points, .geometry_bytes = count * sizeof(*points), .count = count, .position = (esp_vision_libs_point_t){0, 0}, .color = (esp_vision_libs_color_t){0, 0, 0}, .text = (esp_vision_libs_bytes_view_t)
    {
        0
    }
                             };
    return evl_image_backend_draw_run(context, &request, sizeof(*config));
}

esp_vision_libs_status_t esp_vision_libs_image_mask_workspace(
    const esp_vision_libs_image_buffer_t *image,
    size_t *workspace_bytes)
{
    if (!draw_workspace_query_valid(image, workspace_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_image_backend_mask_workspace(image, workspace_bytes);
}

esp_vision_libs_status_t esp_vision_libs_image_mask_rectangle(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_rect_t *rect)
{
    if (!(context &&
            evl_api_destination(image) &&
            evl_api_array(rect, 1, sizeof(*rect)) &&
            rect->width > 0 && rect->height > 0)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    draw_request_t request = {.op = DRAW_IMAGE_MASK_RECTANGLE, .image = image, .config = NULL, .geometry = rect, .geometry_bytes = sizeof(*rect), .count = 0, .position = (esp_vision_libs_point_t){0, 0}, .color = (esp_vision_libs_color_t){0, 0, 0}, .text = (esp_vision_libs_bytes_view_t)
    {
        0
    }
                             };
    return evl_image_backend_draw_run(context, &request, 0);
}

esp_vision_libs_status_t esp_vision_libs_image_mask_circle(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_circle_geometry_t *circle)
{
    if (!(context &&
            evl_api_destination(image) &&
            evl_api_array(circle, 1, sizeof(*circle)) &&
            circle->radius >= 0)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    draw_request_t request = {.op = DRAW_IMAGE_MASK_CIRCLE, .image = image, .config = NULL, .geometry = circle, .geometry_bytes = sizeof(*circle), .count = 0, .position = (esp_vision_libs_point_t){0, 0}, .color = (esp_vision_libs_color_t){0, 0, 0}, .text = (esp_vision_libs_bytes_view_t)
    {
        0
    }
                             };
    return evl_image_backend_draw_run(context, &request, 0);
}

esp_vision_libs_status_t esp_vision_libs_image_mask_ellipse(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *image,
    const esp_vision_libs_ellipse_geometry_t *ellipse)
{
    if (!(context &&
            evl_api_destination(image) &&
            evl_api_array(ellipse, 1, sizeof(*ellipse)) &&
            ellipse->radius_x >= 0 && ellipse->radius_y >= 0 &&
            isfinite(ellipse->rotation_degrees))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    draw_request_t request = {.op = DRAW_IMAGE_MASK_ELLIPSE, .image = image, .config = NULL, .geometry = ellipse, .geometry_bytes = sizeof(*ellipse), .count = 0, .position = (esp_vision_libs_point_t){0, 0}, .color = (esp_vision_libs_color_t){0, 0, 0}, .text = (esp_vision_libs_bytes_view_t)
    {
        0
    }
                             };
    return evl_image_backend_draw_run(context, &request, 0);
}
