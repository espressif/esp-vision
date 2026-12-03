/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_features_backend.h"
#include "evl_image_internal.h"
#include <limits.h>

#ifdef EVL_FEATURE_TEST_HOOKS
void evl_feature_test_scan(void);
#endif

typedef struct {
    feature_op_t operation;
    const esp_vision_libs_image_view_t *image, *template_image;
    const esp_vision_libs_rect_t *roi;
    const void *config;
    void *out, *output_descriptor;
    size_t output_size, item_size;
    bool started;
    void *items;
    size_t capacity, *count, *required, max_results;
    esp_vision_libs_bytes_buffer_t *payload;
    evl_feature_reservation_t *reservation;
} feature_args_t;
static esp_vision_libs_rect_t export_rect(rectangle_t r)
{
    return (esp_vision_libs_rect_t) {
        r.x, r.y, r.w, r.h
    };
}
static void export_corners(esp_vision_libs_point_t out[4], const point_t p[4])
{
    for (int i = 0; i < 4; i++)out[i] = (esp_vision_libs_point_t) {
        p[i].x, p[i].y
    };
}
static esp_vision_libs_status_t feature_execute(evl_imlib_scope_t *scope, void *opaque)
{
    feature_args_t *a = opaque;
    esp_vision_libs_context_t context = evl_imlib_context(scope);
    if (evl_context_overlaps(context, a->output_descriptor, a->output_size) ||
            (a->count && evl_context_overlaps(context, a->items, a->capacity * a->item_size)) ||
            (a->payload && (evl_context_overlaps(context, a->payload, sizeof(*a->payload)) ||
                            evl_context_overlaps(context, a->payload->data, a->payload->capacity_bytes)))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    a->started = true;
    if (a->count) {
        *a->count = 0;
        *a->required = 0;
    }
    if (a->payload) {
        a->payload->size_bytes = 0;
        a->payload->required_bytes = 0;
    }
    // These readers use packed pixels and only modify their own working buffers.
    // Keep staging for Hough and quads so their available arena and sampling stay fixed.
    const bool borrow = a->operation == FEATURE_TEMPLATE || a->operation == FEATURE_EYE ||
                        a->operation == FEATURE_SEGMENTS || a->operation == FEATURE_QR;
    const bool legacy_line_axes = a->reservation && a->reservation->legacy_line_axes;
    image_t image = borrow ? evl_image_borrow_or_stage(context, a->image) : evl_image_stage(a->image);
    rectangle_t roi = evl_image_roi(a->image, a->roi);
    list_t results = {0};
#ifdef EVL_FEATURE_TEST_HOOKS
    evl_feature_test_scan();
#endif
    switch (a->operation) {
    case FEATURE_LINES: {
        const esp_vision_libs_lines_config_t *c = a->config;
        imlib_find_lines(&results, &image, &roi, IM_MIN(c->x_stride, 32768U), IM_MIN(c->y_stride, 32768U),
                         c->threshold, c->theta_margin, c->rho_margin, legacy_line_axes);
        break;
    }
    case FEATURE_SEGMENTS: {
        const esp_vision_libs_line_segments_config_t *c = a->config;
        if (c->threshold > UINT16_MAX) {
            list_init(&results, sizeof(find_lines_list_lnk_data_t));
            break;
        }
        imlib_edl_find_line_segments(&results, &image, &roi, IM_MIN(c->merge_distance, (uint32_t)INT_MAX),
                                     c->max_theta_diff, c->threshold, legacy_line_axes);
        break;
    }
    case FEATURE_CIRCLES: {
        const esp_vision_libs_circles_config_t *c = a->config;
        imlib_find_circles(&results, &image, &roi, IM_MIN(c->x_stride, 32768U), IM_MIN(c->y_stride, 32768U), c->threshold, c->x_margin, c->y_margin, c->r_margin, c->r_min, c->r_max, IM_MIN(c->r_step, 32768U));
        break;
    }
    case FEATURE_RECTANGLES: {
        const esp_vision_libs_rectangles_config_t *c = a->config;
        const bool legacy_quad_peaks = a->reservation && a->reservation->legacy_quad_peaks;
        imlib_find_rects(&results, &image, &roi, c->threshold, legacy_quad_peaks);
        break;
    }
    case FEATURE_QR:
        imlib_find_qrcodes(&results, &image, &roi);
        break;
    case FEATURE_TAGS: {
        const esp_vision_libs_apriltags_config_t *c = a->config;
        imlib_find_apriltags(&results, &image, &roi, (apriltag_families_t)c->families, c->fx, c->fy, c->cx, c->cy, c->estimate_pose);
        break;
    }
    case FEATURE_TEMPLATE: {
        const esp_vision_libs_template_config_t *c = a->config;
        image_t pattern = evl_image_borrow_or_stage(context, a->template_image);
        rectangle_t found = {0};
        float correlation = c->method == ESP_VISION_LIBS_SEARCH_DS ? imlib_template_match_ds(&image, &pattern, &found) : imlib_template_match_ex(&image, &pattern, &roi, (int)c->step, &found);
        esp_vision_libs_template_result_t *out = a->out;
        out->valid = isfinite(correlation) && correlation > c->threshold;
        out->correlation = isfinite(correlation) ? correlation : 0;
        if (out->valid) {
            out->box = export_rect(found);
        }
        return ESP_VISION_LIBS_OK;
    }
    case FEATURE_EYE: {
        point_t center = {-1, -1};
        imlib_find_iris(&image, &center, &roi);
        esp_vision_libs_eye_result_t *out = a->out;
        out->valid = center.x >= 0 && center.y >= 0;
        if (out->valid)out->center = (esp_vision_libs_point_t) {
            center.x, center.y
        };
        return ESP_VISION_LIBS_OK;
    }
    }
    *a->required = list_size(&results);
    size_t bytes = 0;
    if (a->operation == FEATURE_QR) {
        list_for_each(node, (&results)) {
            find_qrcodes_list_lnk_data_t *n = list_get_data(node);
            if (n->payload_len > SIZE_MAX - bytes) {
                return ESP_VISION_LIBS_BACKEND_ERROR;
            }
            bytes += n->payload_len;
        }
        a->payload->required_bytes = bytes;
    }
    if (*a->required > a->max_results ||
            (a->payload && bytes > ((const esp_vision_libs_codes_config_t *)a->config)->max_payload_bytes)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    uint8_t *payload_data = a->payload ? a->payload->data : NULL;
    if (a->reservation && *a->required) {
        if (*a->required > SIZE_MAX / a->item_size) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        const size_t items_bytes = *a->required * a->item_size;
        evl_feature_reservation_t *reservation = a->reservation;
        // The binding may collect its heap and run finalizers that also call Libs.
        void *state = evl_native_pause();
        const esp_vision_libs_status_t status = reservation->allocate(
                                                    reservation->user, items_bytes, bytes, &reservation->items, &reservation->payload);
        evl_native_resume(state);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
        a->items = reservation->items;
        payload_data = reservation->payload;
        if (!evl_api_array(a->items, items_bytes, 1) || !evl_api_array(payload_data, bytes, 1)) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    } else if (*a->required > a->capacity || (a->payload && bytes > a->payload->capacity_bytes)) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    size_t index = 0, offset = 0;
    list_for_each(node, (&results)) {
        void *data = list_get_data(node);
        switch (a->operation) {
        case FEATURE_LINES:
        case FEATURE_SEGMENTS:
            ((esp_vision_libs_line_t *)a->items)[index] = evl_image_export_line(data);
            break;
        case FEATURE_CIRCLES: {
            find_circles_list_lnk_data_t *n = data;
            ((esp_vision_libs_circle_t *)a->items)[index] = (esp_vision_libs_circle_t) {
                .circle = {n->p.x, n->p.y, n->r}, .magnitude = n->magnitude
            };
            break;
        }
        case FEATURE_RECTANGLES: {
            find_rects_list_lnk_data_t *n = data;
            esp_vision_libs_rectangle_t *o = (esp_vision_libs_rectangle_t *)a->items + index;
            *o = (esp_vision_libs_rectangle_t) {
                .box = export_rect(n->rect), .magnitude = n->magnitude
            };
            export_corners(o->corners, n->corners);
            break;
        }
        case FEATURE_QR: {
            find_qrcodes_list_lnk_data_t *n = data;
            esp_vision_libs_qrcode_t *o = (esp_vision_libs_qrcode_t *)a->items + index;
            *o = (esp_vision_libs_qrcode_t) {
                .box = export_rect(n->rect), .payload = {offset, n->payload_len}, .version = n->version, .mask = n->mask, .ecc_level = n->ecc_level == 0 ? ESP_VISION_LIBS_ECC_M : n->ecc_level == 1 ? ESP_VISION_LIBS_ECC_L : n->ecc_level == 2 ? ESP_VISION_LIBS_ECC_H : ESP_VISION_LIBS_ECC_Q, .data_type = n->data_type == 1 ? ESP_VISION_LIBS_QR_NUMERIC : n->data_type == 2 ? ESP_VISION_LIBS_QR_ALPHANUMERIC : n->data_type == 4 ? ESP_VISION_LIBS_QR_BINARY : n->data_type == 8 ? ESP_VISION_LIBS_QR_KANJI : ESP_VISION_LIBS_QR_MIXED, .eci = n->eci
            };
            export_corners(o->corners, n->corners);
            if (n->payload_len) {
                memcpy(payload_data + offset, n->payload, n->payload_len);
            }
            offset += n->payload_len;
            break;
        }
        case FEATURE_TAGS: {
            find_apriltags_list_lnk_data_t *n = data;
            const esp_vision_libs_apriltags_config_t *c = a->config;
            esp_vision_libs_apriltag_t *o = (esp_vision_libs_apriltag_t *)a->items + index;
            *o = (esp_vision_libs_apriltag_t) {
                .box = export_rect(n->rect), .id = n->id, .family = (esp_vision_libs_tag_family_t)n->family, .centroid_x = n->centroid_x, .centroid_y = n->centroid_y, .rotation_radians = atan2f((float)n->corners[1].y - n->corners[0].y, (float)n->corners[1].x - n->corners[0].x), .decision_margin = n->decision_margin, .goodness = n->goodness, .hamming = n->hamming, .pose_valid = c->estimate_pose
            };
            export_corners(o->corners, n->corners);
            if (c->estimate_pose) {
                o->translation[0] = n->x_translation;
                o->translation[1] = n->y_translation;
                o->translation[2] = n->z_translation;
                o->rotation_radians_xyz[0] = n->x_rotation;
                o->rotation_radians_xyz[1] = n->y_rotation;
                o->rotation_radians_xyz[2] = n->z_rotation;
            }
            break;
        }
        default:
            break;
        }
        index++;
    }
    *a->count = index;
    if (a->payload) {
        a->payload->size_bytes = bytes;
    }
    return ESP_VISION_LIBS_OK;
}
static esp_vision_libs_status_t feature_run(esp_vision_libs_context_t context, feature_op_t operation,
                                            const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi, const void *config,
                                            size_t config_size, void *out, const esp_vision_libs_image_view_t *template_image,
                                            esp_vision_libs_bytes_buffer_t *payload, evl_feature_reservation_t *reservation)
{
    feature_args_t a = {.operation = operation, .image = image, .template_image = template_image,
                        .roi = roi, .config = config, .out = out, .payload = payload, .reservation = reservation
                       };
    union {
        esp_vision_libs_template_result_t template_result;
        esp_vision_libs_eye_result_t eye_result;
    } staged = {0};
    a.output_descriptor = out;
    size_t item_size = 0;
#define FEATURE_OUTPUT(T,C) do {T *o=out;a.items=o->items;a.capacity=o->capacity;a.count=&o->count;a.required=&o->required_count;a.max_results=((const C *)config)->max_results;item_size=sizeof(*o->items);a.output_size=sizeof(*o);}while(0)
    switch (operation) {
    case FEATURE_LINES:
        FEATURE_OUTPUT(esp_vision_libs_line_buffer_t, esp_vision_libs_lines_config_t);
        break;
    case FEATURE_SEGMENTS:
        FEATURE_OUTPUT(esp_vision_libs_line_buffer_t, esp_vision_libs_line_segments_config_t);
        break;
    case FEATURE_CIRCLES:
        FEATURE_OUTPUT(esp_vision_libs_circle_buffer_t, esp_vision_libs_circles_config_t);
        break;
    case FEATURE_RECTANGLES:
        FEATURE_OUTPUT(esp_vision_libs_rectangle_buffer_t, esp_vision_libs_rectangles_config_t);
        break;
    case FEATURE_QR:
        FEATURE_OUTPUT(esp_vision_libs_qrcode_buffer_t, esp_vision_libs_codes_config_t);
        break;
    case FEATURE_TAGS:
        FEATURE_OUTPUT(esp_vision_libs_apriltag_buffer_t, esp_vision_libs_apriltags_config_t);
        break;
    case FEATURE_TEMPLATE:
        a.out = &staged.template_result;
        a.output_size = sizeof(staged.template_result);
        break;
    case FEATURE_EYE:
        a.out = &staged.eye_result;
        a.output_size = sizeof(staged.eye_result);
        break;
    }
    a.item_size = item_size;
#undef FEATURE_OUTPUT
    if (evl_api_overlap(a.items, a.capacity * item_size, image->data, image->size_bytes) || evl_api_overlap(a.items, a.capacity * item_size, image, sizeof(*image)) || evl_api_overlap(a.items, a.capacity * item_size, roi, roi ? sizeof(*roi) : 0) || evl_api_overlap(a.items, a.capacity * item_size, config, config_size)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (payload && (evl_api_overlap(payload->data, payload->capacity_bytes, image->data, image->size_bytes) || evl_api_overlap(payload->data, payload->capacity_bytes, image, sizeof(*image)) || evl_api_overlap(payload->data, payload->capacity_bytes, roi, roi ? sizeof(*roi) : 0) || evl_api_overlap(payload->data, payload->capacity_bytes, config, config_size))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (operation == FEATURE_TEMPLATE || operation == FEATURE_EYE) {
        if (image->format != ESP_VISION_LIBS_GRAY8 || (template_image && template_image->format != ESP_VISION_LIBS_GRAY8)) {
            return ESP_VISION_LIBS_UNSUPPORTED;
        }
    } else if (image->format != ESP_VISION_LIBS_GRAY8 && image->format != ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (operation == FEATURE_TEMPLATE && ((const esp_vision_libs_template_config_t *)config)->step > INT_MAX) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_native_execute(context, feature_execute, &a);
    if (status == ESP_VISION_LIBS_OK) {
        if (operation == FEATURE_TEMPLATE) {
            *(esp_vision_libs_template_result_t *)out = staged.template_result;
        } else if (operation == FEATURE_EYE) {
            *(esp_vision_libs_eye_result_t *)out = staged.eye_result;
        }
    } else if (a.started && a.count) {
        *a.count = 0;
        if (status != ESP_VISION_LIBS_BUFFER_TOO_SMALL) {
            *a.required = 0;
        }
        if (payload) {
            payload->size_bytes = 0;
            if (status != ESP_VISION_LIBS_BUFFER_TOO_SMALL) {
                payload->required_bytes = 0;
            }
        }
    }
    return status;
}

esp_vision_libs_status_t evl_imlib_feature_run(esp_vision_libs_context_t context, feature_op_t operation,
                                               const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi, const void *config,
                                               size_t config_size, void *out, const esp_vision_libs_image_view_t *template_image,
                                               esp_vision_libs_bytes_buffer_t *payload)
{
    return feature_run(context, operation, image, roi, config, config_size, out, template_image, payload, NULL);
}

esp_vision_libs_status_t evl_imlib_feature_run_reserved(esp_vision_libs_context_t context, feature_op_t operation,
                                                        const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi, const void *config,
                                                        size_t config_size, void *out, esp_vision_libs_bytes_buffer_t *payload, evl_feature_reservation_t *reservation)
{
    return feature_run(context, operation, image, roi, config, config_size, out, NULL, payload, reservation);
}
