/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
// Controls for the native P4 benchmark. Both arms must use software. A/B
// equivalence is checked separately from known fixture answers.
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vision_libs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "../../vision_libs_s2/qr_fixture.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void evtest_reset(int enable);
extern unsigned evtest_hits(void);
extern unsigned evtest_mask(void);

#define OPERATIONS(X) \
    X(image_invert) X(image_mode) X(image_midpoint) X(image_mean) \
    X(image_convolve) X(image_laplacian) X(image_bilateral) X(image_histeq) \
    X(image_copy) X(image_crop) X(image_get_pixel) X(image_set_pixel) \
    X(image_colorize) X(color_convert) X(bayer_rgb565) X(resize_bilinear) X(resize_bicubic) \
    X(draw_arrow) X(draw_cross) X(draw_line) X(draw_polyline) X(draw_circle) \
    X(draw_ellipse) X(draw_keypoints) X(draw_text) \
    X(image_mask_rectangle) X(image_mask_circle) X(image_mask_ellipse) \
    X(image_histogram) X(image_statistics) X(image_regression) \
    X(histogram_percentile) X(histogram_threshold) X(histogram_statistics) \
    X(image_encode) X(encode_bmp) X(encode_pnm) X(jpeg_encode_growing) \
    X(jpeg_transcode_growing) X(image_transform_encoded) \
    X(find_blobs) X(find_blobs_each) X(find_eye) \
    X(find_lines) X(find_lines_with_allocator) X(find_line_segments) X(find_line_segments_with_allocator) \
    X(find_rectangles) X(find_rectangles_with_allocator) X(find_circles) X(find_circles_with_allocator) \
    X(find_apriltags) X(find_apriltags_with_allocator) X(find_qrcodes) X(find_qrcodes_with_allocator) \
    X(find_barcodes) X(find_barcodes_with_allocator)

#define ID(name) OP_ ## name,
typedef enum {
    OPERATIONS(ID)
    OP_COUNT
} control_t;
#define NAME(name) #name,
static const char *const names[] = {OPERATIONS(NAME)};
enum {
    N = 30,
    SIDE = 64,
    AREA = SIDE * SIDE,
    MAX_DATA = 32768,
    BORDER = 32,
    CHECK_BYTE = 0x5b,
};

typedef union {
    esp_vision_libs_blob_t blobs[16];
    esp_vision_libs_line_t lines[128];
    esp_vision_libs_rectangle_t rectangles[16];
    esp_vision_libs_circle_t circles[64];
    esp_vision_libs_apriltag_t tags[4];
    esp_vision_libs_qrcode_t qr[4];
    esp_vision_libs_barcode_t barcode[4];
    esp_vision_libs_eye_result_t eye;
    esp_vision_libs_regression_result_t regression;
    esp_vision_libs_channel_values_t values;
    esp_vision_libs_statistics_t stats;
    esp_vision_libs_color_value_t color;
    esp_vision_libs_pixel_t pixel;
    float bins[256];
    uint8_t bytes[MAX_DATA];
} data_t;

typedef struct {
    uint8_t before[BORDER];
    data_t data;
    uint8_t after[BORDER];
    uint8_t payload[64];
    size_t count;
    size_t length;
} answer_t;

typedef struct {
    uint8_t input[MAX_DATA];
    uint8_t backup[MAX_DATA];
    uint8_t jpeg[MAX_DATA];
    esp_vision_libs_bytes_view_t encoded;
    uint16_t palette[256];
    float bins[256];
    answer_t answer;
    answer_t reference;
} fixture_t;

static esp_vision_libs_status_t collect(void *user, const esp_vision_libs_blob_view_t *view)
{
    answer_t *a = user;
    if (a->count >= 16) {
        return ESP_VISION_LIBS_CALLBACK_ERROR;
    }
    a->data.blobs[a->count++] = *view->blob;
    return ESP_VISION_LIBS_OK;
}

static esp_vision_libs_status_t reserve_results(void *user, size_t bytes, size_t alignment, size_t payload,
                                                esp_vision_libs_result_storage_t *out)
{
    answer_t *a = user;
    if (!alignment || (uintptr_t)&a->data % alignment || bytes > sizeof(a->data) || payload > sizeof(a->payload)) {
        return ESP_VISION_LIBS_CALLBACK_ERROR;
    }
    out->items = &a->data;
    out->items_capacity_bytes = bytes;
    if (payload) {
        out->payload = a->payload;
        out->payload_capacity_bytes = payload;
    }
    return ESP_VISION_LIBS_OK;
}

static esp_vision_libs_status_t reserve_jpeg(void *user, size_t required, void **data, size_t *capacity)
{
    if (required > MAX_DATA) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    *data = user;
    *capacity = MAX_DATA;
    return ESP_VISION_LIBS_OK;
}

// Same geometric targets, QR and Tag16h5 ID 0 as the native S2 contracts.
static esp_vision_libs_image_view_t prepare(control_t op, fixture_t *f)
{
    unsigned w = SIDE;
    unsigned h = SIDE;
    uint8_t *p = f->input;
    memset(p, 0, MAX_DATA);
    if (op == OP_find_qrcodes || op == OP_find_qrcodes_with_allocator) {
        w = h = 87;
        memset(p, 255, w * h);
        for (unsigned y = 12; y < 75; y++) {
            for (unsigned x = 12; x < 75; x++) {
                p[y * w + x] = qr_modules[y / 3 - 4][x / 3 - 4] == '1' ? 0 : 255;
            }
        }
    } else if (op == OP_find_apriltags || op == OP_find_apriltags_with_allocator) {
        w = h = 80;
        memset(p, 255, w * h);
        for (unsigned y = 16; y < 64; y++) {
            for (unsigned x = 16; x < 64; x++) {
                const bool inside = x >= 24 && x < 56 && y >= 24 && y < 56;
                const unsigned bit = (y / 8 - 3) * 4 + (x / 8 - 3);
                p[y * w + x] = inside && ((0x231bU >> (15 - bit)) & 1) ? 255 : 0;
            }
        }
    } else if (op == OP_find_barcodes || op == OP_find_barcodes_with_allocator) {
        // EAN-13 4006381333931, including guards, with 12 quiet modules on either side.
        const char pattern[] = "10100011010100111010111101111010001001011001101010100001010000101000010111010010000101100110101";
        w = 357;
        memset(p, 255, w * h);
        for (unsigned y = 4; y < 60; y++) {
            for (unsigned x = 0; x < 95; x++) {
                memset(p + y * w + 36 + x * 3, pattern[x] == '1' ? 0 : 255, 3);
            }
        }
    } else if (op == OP_find_eye || op == OP_find_circles || op == OP_find_circles_with_allocator) {
        for (int y = -32; y < 32; y++) {
            for (int x = -32; x < 32; x++) {
                p[(y + 32) * w + (x + 32)] = ((x * x + y * y <= 144) != (op == OP_find_eye)) ? 255 : 0;
            }
        }
    } else if (op >= OP_find_blobs) {
        for (unsigned y = 12; y < 52; y++) {
            for (unsigned x = 12; x < 52; x++) {
                const unsigned value = x == 12 || x == 51 ? 128 : 255;
                p[y * w + x] = y == 12 || y == 51 ? (value + 1) / 2 : value;
            }
        }
    } else {
        for (unsigned i = 0; i < AREA; i++) {
            p[i] = (i * 17 + i / SIDE * 5) & 255;
        }
    }
    memcpy(f->backup, p, w * h);
    return (esp_vision_libs_image_view_t) {
        p, w * h, w, h, w, ESP_VISION_LIBS_GRAY8
    };
}

static esp_vision_libs_status_t detect(control_t op, esp_vision_libs_context_t ctx,
                                       const esp_vision_libs_image_view_t *src, answer_t *a)
{
    const esp_vision_libs_result_allocator_t allocator = {reserve_results, a};
    const esp_vision_libs_codes_config_t codes = {4, sizeof(a->payload)};
    const bool allocated = op >= OP_find_lines && (op - OP_find_lines) % 2;
    esp_vision_libs_bytes_buffer_t payload = {0};
    if (!allocated) {
        payload.data = a->payload;
        payload.capacity_bytes = sizeof(a->payload);
    }
    esp_vision_libs_status_t status;
    if (op == OP_find_blobs || op == OP_find_blobs_each) {
        const esp_vision_libs_threshold_t range = {{200}, {255}};
        const esp_vision_libs_blobs_config_t cfg = {
            .thresholds = {&range, 1, false}, .x_stride = 1, .y_stride = 1, .max_results = 16,
        };
        if (op == OP_find_blobs_each) {
            return esp_vision_libs_find_blobs_each(ctx, src, NULL, &cfg, NULL, collect, a);
        }
        esp_vision_libs_u32_buffer_t bins = {0};
        esp_vision_libs_blob_buffer_t out = {a->data.blobs, 16, 0, 0};
        status = esp_vision_libs_find_blobs(ctx, src, NULL, &cfg, NULL, &out, &bins);
        a->count = out.count;
    } else if (op == OP_find_eye) {
        const esp_vision_libs_rect_t roi = {0, 0, SIDE, SIDE};
        status = esp_vision_libs_find_eye(ctx, src, &roi, &a->data.eye);
        a->count = a->data.eye.valid;
    } else if (op <= OP_find_line_segments_with_allocator) {
        esp_vision_libs_line_buffer_t out = {allocated ? NULL : a->data.lines, allocated ? 0 : 128, 0, 0};
        if (op <= OP_find_lines_with_allocator) {
            const esp_vision_libs_lines_config_t cfg = {1, 1, 1000, 10, 10, 128};
            status = allocated ? esp_vision_libs_find_lines_with_allocator(ctx, src, NULL, &cfg, false, &allocator, &out) :
                     esp_vision_libs_find_lines(ctx, src, NULL, &cfg, &out);
        } else {
            const esp_vision_libs_line_segments_config_t cfg = {0, 15, 100, 128};
            status = allocated ? esp_vision_libs_find_line_segments_with_allocator(ctx, src, NULL, &cfg, false, &allocator, &out) :
                     esp_vision_libs_find_line_segments(ctx, src, NULL, &cfg, &out);
        }
        a->count = out.count;
    } else if (op <= OP_find_rectangles_with_allocator) {
        esp_vision_libs_rectangle_buffer_t out = {allocated ? NULL : a->data.rectangles, allocated ? 0 : 16, 0, 0};
        const esp_vision_libs_rectangles_config_t cfg = {1000, 16};
        status = allocated ? esp_vision_libs_find_rectangles_with_allocator(ctx, src, NULL, &cfg, false, &allocator, &out) :
                 esp_vision_libs_find_rectangles(ctx, src, NULL, &cfg, &out);
        a->count = out.count;
    } else if (op <= OP_find_circles_with_allocator) {
        esp_vision_libs_circle_buffer_t out = {allocated ? NULL : a->data.circles, allocated ? 0 : 64, 0, 0};
        const esp_vision_libs_circles_config_t cfg = {1, 1, 1000, 5, 5, 5, 10, 14, 1, 64};
        status = allocated ? esp_vision_libs_find_circles_with_allocator(ctx, src, NULL, &cfg, &allocator, &out) :
                 esp_vision_libs_find_circles(ctx, src, NULL, &cfg, &out);
        a->count = out.count;
    } else if (op <= OP_find_apriltags_with_allocator) {
        esp_vision_libs_apriltag_buffer_t out = {allocated ? NULL : a->data.tags, allocated ? 0 : 4, 0, 0};
        const esp_vision_libs_apriltags_config_t cfg = {.families = ESP_VISION_LIBS_TAG16H5, .max_results = 4};
        status = allocated ? esp_vision_libs_find_apriltags_with_allocator(ctx, src, NULL, &cfg, &allocator, &out) :
                 esp_vision_libs_find_apriltags(ctx, src, NULL, &cfg, &out);
        a->count = out.count;
    } else if (op <= OP_find_qrcodes_with_allocator) {
        esp_vision_libs_qrcode_buffer_t out = {allocated ? NULL : a->data.qr, allocated ? 0 : 4, 0, 0};
        status = allocated ? esp_vision_libs_find_qrcodes_with_allocator(ctx, src, NULL, &codes, &allocator, &out, &payload) :
                 esp_vision_libs_find_qrcodes(ctx, src, NULL, &codes, &out, &payload);
        a->count = out.count;
        a->length = payload.size_bytes;
    } else {
#if ESP_VISION_LIBS_HAS_BARCODE
        esp_vision_libs_barcode_buffer_t out = {allocated ? NULL : a->data.barcode, allocated ? 0 : 4, 0, 0};
        status = allocated ? esp_vision_libs_find_barcodes_with_allocator(ctx, src, NULL, &codes, &allocator, &out, &payload) :
                 esp_vision_libs_find_barcodes(ctx, src, NULL, &codes, &out, &payload);
        a->count = out.count;
        a->length = payload.size_bytes;
#else
        return ESP_VISION_LIBS_UNSUPPORTED;
#endif
    }
    return status;
}

static esp_vision_libs_status_t execute(control_t op, esp_vision_libs_context_t ctx,
                                        const esp_vision_libs_image_view_t *src, fixture_t *f)
{
    answer_t *a = &f->answer;
    if (op >= OP_find_blobs) {
        return detect(op, ctx, src, a);
    }
    esp_vision_libs_image_buffer_t dst = {a->data.bytes, AREA, SIDE, SIDE, SIDE, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_rect_t rect = {8, 8, 32, 32};
    const esp_vision_libs_circle_geometry_t circle = {32, 32, 18};
    const esp_vision_libs_ellipse_geometry_t ellipse = {32, 32, 16, 11, 30};
    const esp_vision_libs_segment_t line = {{9, 8}, {51, 52}};
    const esp_vision_libs_marker_config_t marker = {.style = {.color = {255, 255, 255}, .thickness = 2}, .size = 7};
    const esp_vision_libs_histogram_config_t hist = {.bin_count = {256}};
    const esp_vision_libs_histogram_view_t view = {ESP_VISION_LIBS_CHANNEL_GRAY, {256}, {f->bins}};
    switch (op) {
    case OP_image_invert: {
        const esp_vision_libs_mask_config_t cfg = {0};
        return esp_vision_libs_image_invert(ctx, src, NULL, &cfg, &dst);
    }
    case OP_image_mode:
    case OP_image_mean: {
        const esp_vision_libs_filter_config_t cfg = {.radius = 1};
        return op == OP_image_mean ? esp_vision_libs_image_mean(ctx, src, NULL, &cfg, &dst) :
               esp_vision_libs_image_mode(ctx, src, NULL, &cfg, &dst);
    }
    case OP_image_midpoint: {
        const esp_vision_libs_midpoint_config_t cfg = {.common.radius = 1, .bias = 0.5f};
        return esp_vision_libs_image_midpoint(ctx, src, NULL, &cfg, &dst);
    }
    case OP_image_convolve: {
        const int32_t kernel[] = {0, -1, 0, -1, 5, -1, 0, -1, 0};
        const esp_vision_libs_convolve_config_t cfg = {
            .common.radius = 1, .kernel = kernel, .kernel_count = 9, .multiplier = 1,
        };
        return esp_vision_libs_image_convolve(ctx, src, NULL, &cfg, &dst);
    }
    case OP_image_laplacian: {
        const esp_vision_libs_laplacian_config_t cfg = {.common.radius = 1, .multiplier = 1};
        return esp_vision_libs_image_laplacian(ctx, src, NULL, &cfg, &dst);
    }
    case OP_image_bilateral: {
        const esp_vision_libs_bilateral_config_t cfg = {.common.radius = 1, .color_sigma = 0.2f, .space_sigma = 1};
        return esp_vision_libs_image_bilateral(ctx, src, NULL, &cfg, &dst);
    }
    case OP_image_histeq: {
        const esp_vision_libs_histeq_config_t cfg = {.clip_limit = 2};
        return esp_vision_libs_image_histeq(ctx, src, NULL, &cfg, &dst);
    }
    case OP_image_copy:
        return esp_vision_libs_image_copy(ctx, src, &dst);
    case OP_image_crop:
        dst.width = dst.height = dst.stride_bytes = 32;
        return esp_vision_libs_image_crop(ctx, src, &rect, &dst);
    case OP_image_get_pixel:
        return esp_vision_libs_image_get_pixel(src, 15, 8, &a->data.pixel);
    case OP_image_set_pixel:
        return esp_vision_libs_image_set_pixel(&dst, 15, 8, 113);
    case OP_image_colorize:
    case OP_bayer_rgb565: {
        dst.capacity_bytes = 2 * AREA;
        dst.stride_bytes = 2 * SIDE;
        dst.format = ESP_VISION_LIBS_RGB565_LE;
        if (op == OP_image_colorize) {
            const esp_vision_libs_colorize_config_t cfg = {f->palette, 256};
            return esp_vision_libs_image_colorize(ctx, src, NULL, &cfg, &dst);
        }
        esp_vision_libs_image_view_t raw = *src;
        raw.format = ESP_VISION_LIBS_BAYER_BGGR8;
        return esp_vision_libs_image_convert(ctx, &raw, NULL, &dst);
    }
    case OP_color_convert: {
        const esp_vision_libs_color_value_t pixel = {ESP_VISION_LIBS_COLOR_RGB, {62, 83, 194}};
        return esp_vision_libs_color_convert(&pixel, ESP_VISION_LIBS_COLOR_LAB, &a->data.color);
    }
    case OP_resize_bilinear:
    case OP_resize_bicubic: {
        const esp_vision_libs_resize_config_t cfg = {
            op == OP_resize_bilinear ? ESP_VISION_LIBS_BILINEAR : ESP_VISION_LIBS_BICUBIC
        };
        dst.width = dst.height = dst.stride_bytes = 43;
        return esp_vision_libs_image_resize(ctx, src, NULL, &cfg, &dst);
    }
    case OP_draw_arrow:
        return esp_vision_libs_draw_arrow(ctx, &dst, &line, &marker);
    case OP_draw_cross:
        return esp_vision_libs_draw_cross(ctx, &dst, line.p1, &marker);
    case OP_draw_line:
        return esp_vision_libs_draw_line(ctx, &dst, &line, &marker.style);
    case OP_draw_polyline: {
        const esp_vision_libs_point_t points[] = {{0, 0}, {25, 18}, {60, 10}, {8, 52}};
        return esp_vision_libs_draw_polyline(ctx, &dst, points, 4, &marker);
    }
    case OP_draw_circle:
        return esp_vision_libs_draw_circle(ctx, &dst, &circle, &marker.style);
    case OP_draw_ellipse:
        return esp_vision_libs_draw_ellipse(ctx, &dst, &ellipse, &marker.style);
    case OP_draw_keypoints: {
        const esp_vision_libs_draw_keypoint_t points[] = {{22, 18, 45}, {42, 35, 100}};
        return esp_vision_libs_draw_keypoints(ctx, &dst, points, 2, &marker);
    }
    case OP_draw_text: {
        const esp_vision_libs_text_config_t cfg = {.color = {255, 255, 255}, .scale = 1};
        const esp_vision_libs_bytes_view_t text = {(const uint8_t *)"P4X", 3};
        return esp_vision_libs_draw_text(ctx, &dst, line.p1, text, &cfg);
    }
    case OP_image_mask_rectangle:
        return esp_vision_libs_image_mask_rectangle(ctx, &dst, &rect);
    case OP_image_mask_circle:
        return esp_vision_libs_image_mask_circle(ctx, &dst, &circle);
    case OP_image_mask_ellipse:
        return esp_vision_libs_image_mask_ellipse(ctx, &dst, &ellipse);
    case OP_image_histogram: {
        esp_vision_libs_histogram_buffer_t out = {.bins = {{a->data.bins, 256, 0, 0}}};
        return esp_vision_libs_image_histogram(ctx, src, NULL, &hist, &out);
    }
    case OP_image_statistics:
        return esp_vision_libs_image_statistics(ctx, src, NULL, &hist, &a->data.stats);
    case OP_image_regression: {
        const esp_vision_libs_threshold_t range = {{192}, {255}};
        const esp_vision_libs_regression_config_t cfg = {.thresholds = {&range, 1, false}, .x_stride = 2, .y_stride = 1};
        return esp_vision_libs_image_regression(ctx, src, NULL, &cfg, &a->data.regression);
    }
    case OP_histogram_percentile:
        return esp_vision_libs_histogram_percentile(&view, 0.5f, &a->data.values);
    case OP_histogram_threshold:
        return esp_vision_libs_histogram_threshold(&view, &a->data.values);
    case OP_histogram_statistics:
        return esp_vision_libs_histogram_statistics(&view, &a->data.stats);
    case OP_image_transform_encoded: {
        const esp_vision_libs_transform_config_t cfg = {
            .x_scale = 1, .y_scale = 1, .black_background = true, .rgb_channel = -1, .alpha = 255,
        };
        return esp_vision_libs_image_transform_encoded(f->encoded, ESP_VISION_LIBS_GRAY8, NULL, &cfg, &dst);
    }
    case OP_image_encode:
    case OP_encode_bmp:
    case OP_encode_pnm:
    case OP_jpeg_encode_growing:
    case OP_jpeg_transcode_growing: {
        esp_vision_libs_encode_config_t cfg = {ESP_VISION_LIBS_CODEC_JPEG, 70, ESP_VISION_LIBS_JPEG_AUTO};
        esp_vision_libs_bytes_buffer_t out = {0};
        esp_vision_libs_status_t status;
        if (op == OP_jpeg_encode_growing) {
            status = esp_vision_libs_jpeg_encode_growing(src, NULL, NULL, &cfg, reserve_jpeg, a->data.bytes, &out);
        } else if (op == OP_jpeg_transcode_growing) {
            status = esp_vision_libs_jpeg_transcode_growing(f->encoded, ESP_VISION_LIBS_GRAY8, NULL, NULL,
                                                            &cfg, reserve_jpeg, a->data.bytes, &out);
        } else {
            if (op != OP_image_encode) {
                cfg.codec = op == OP_encode_bmp ? ESP_VISION_LIBS_CODEC_BMP : ESP_VISION_LIBS_CODEC_PNM;
                cfg.quality = 0;
            }
            out.data = a->data.bytes;
            out.capacity_bytes = MAX_DATA;
            status = esp_vision_libs_image_encode(ctx, src, &cfg, &out);
        }
        a->length = out.size_bytes;
        return status;
    }
    default:
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
}

static int known_answer(control_t op, const fixture_t *f)
{
    const answer_t *a = &f->answer;
    const uint8_t *p = a->data.bytes;
    switch (op) {
    case OP_image_copy:
        return !memcmp(p, f->input, AREA);
    case OP_image_crop:
        for (int y = 0; y < 32; y++) {
            if (memcmp(p + y * 32, f->input + (y + 8) * SIDE + 8, 32)) {
                return 0;
            }
        }
        return 1;
    case OP_image_get_pixel:
        return a->data.pixel.native_value == f->input[8 * SIDE + 15];
    case OP_image_set_pixel:
        return p[8 * SIDE + 15] == 113;
    case OP_image_invert:
        for (int i = 0; i < AREA; i++) {
            if (p[i] + f->input[i] != 255) {
                return 0;
            }
        }
        return 1;
    case OP_image_colorize:
        for (int i = 0; i < AREA; i++) {
            if ((p[i * 2] | (p[i * 2 + 1] << 8)) != f->palette[f->input[i]]) {
                return 0;
            }
        }
        return 1;
    case OP_image_histogram:
        return !memcmp(f->bins, a->data.bins, sizeof(f->bins));
    case OP_image_encode:
    case OP_jpeg_encode_growing:
    case OP_jpeg_transcode_growing:
        return a->length <= MAX_DATA && esp_vision_libs_jpeg_validate(p, a->length, SIDE, SIDE);
    case OP_encode_bmp:
        return a->length > AREA && !memcmp(p, "BM", 2);
    case OP_encode_pnm:
        return a->length > AREA && !memcmp(p, "P5", 2);
    case OP_find_eye:
        return a->data.eye.valid && abs(a->data.eye.center.x - 32) <= 2 && abs(a->data.eye.center.y - 32) <= 2;
    case OP_find_apriltags:
    case OP_find_apriltags_with_allocator:
        return a->count == 1 && a->data.tags[0].id == 0 && a->data.tags[0].hamming == 0;
    case OP_find_qrcodes:
    case OP_find_qrcodes_with_allocator:
        return a->count == 1 && a->length == 13 && !memcmp(a->payload, "ESP-VISION S2", 13);
    case OP_find_barcodes:
    case OP_find_barcodes_with_allocator:
        return a->count == 1 && a->length == 13 && !memcmp(a->payload, "4006381333931", 13);
    default:
        return op >= OP_find_blobs ? (int)(a->count > 0) : -1;
    }
}

static int compare(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static bool measure(control_t op, fixture_t *f)
{
    const esp_vision_libs_context_config_t config = {
        .workspace_internal_bytes = 65536, .workspace_psram_bytes = 1024 * 1024,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t ctx = NULL;
    if (esp_vision_libs_context_create(&config, &ctx) != ESP_VISION_LIBS_OK) {
        printf("SW_ERROR name=%s context\n", names[op]);
        return false;
    }
    const esp_vision_libs_image_view_t src = prepare(op, f);
    int times[2][N];
    unsigned hits[2] = {0}, masks[2] = {0};
    bool exact = true, guard = true;
    int error = 0;
    answer_t *a = &f->answer;
    for (int i = -3; i < N; i++) {
        for (int j = 0; j < 2; j++) {
            const int arm = (i + 3 + j) % 2;
            memset(a, 0, sizeof(*a));
            memset(a->before, CHECK_BYTE, BORDER);
            memset(a->after, CHECK_BYTE, BORDER);
            if (op >= OP_draw_arrow && op <= OP_image_mask_ellipse) {
                memcpy(a->data.bytes, f->input, AREA);
            }
            evtest_reset(arm);
            int64_t start = esp_timer_get_time();
            esp_vision_libs_status_t status = execute(op, ctx, &src, f);
            int elapsed = esp_timer_get_time() - start;
            if (i >= 0) {
                times[arm][i] = elapsed;
                hits[arm] += evtest_hits();
                masks[arm] |= evtest_mask();
            }
            if (status && !error) {
                error = status;
            }
            guard &= !memcmp(f->input, f->backup, src.width * src.height);
            for (int k = 0; k < BORDER; k++) {
                guard &= a->before[k] == CHECK_BYTE && a->after[k] == CHECK_BYTE;
            }
            if (i == -3 && !j) {
                memcpy(&f->reference, a, sizeof(*a));
            } else {
                exact &= !memcmp(&f->reference, a, sizeof(*a));
            }
        }
#if CONFIG_IDF_TARGET_ESP32S3
        // A QR pair takes about 260 ms on S3. Leave IDLE0 a full tick
        // outside each timed pair, even when the delay starts near a tick.
        vTaskDelay(2);
#else
        if (!(i % 8)) {
            vTaskDelay(1);
        }
#endif
    }
    esp_vision_libs_memory_info_t mem = {0};
    if (esp_vision_libs_context_get_memory_info(ctx, &mem) || esp_vision_libs_context_destroy(&ctx)) {
        abort();
    }
    for (int arm = 0; arm < 2; arm++) {
        qsort(times[arm], N, sizeof(int), compare);
    }
    int known = known_answer(op, f);
    bool dispatch = !hits[0] && !hits[1] && !masks[0] && !masks[1];
    printf("SW name=%s w=%u h=%u n=%d a50=%d a95=%d b50=%d b95=%d ahit=%u bhit=%u amask=%u bmask=%u "
           "exact=%d guard=%d status=%d expect=0 dispatch=%d count=%zu length=%zu oracle=%d int=%zu psram=%zu\n",
           names[op], (unsigned)src.width, (unsigned)src.height, N, times[0][14], times[0][28], times[1][14],
           times[1][28], hits[0], hits[1], masks[0], masks[1], exact, guard, error, dispatch, a->count, a->length,
           known, mem.workspace_internal_high_water, mem.workspace_psram_high_water);
    return exact && guard && !error && dispatch && known;
}

void run_software(void)
{
    fixture_t *f = heap_caps_aligned_alloc(128, sizeof(*f), MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM);
    if (!f) {
        abort();
    }
    memset(f, 0, sizeof(*f));
    prepare(OP_image_copy, f);
    // Use a color JPEG so the two GRAY8 controls exercise software luma extraction.
    const esp_vision_libs_image_view_t initial = {
        f->input, 2 * AREA, SIDE, SIDE, 2 * SIDE, ESP_VISION_LIBS_RGB565_LE
    };
    esp_vision_libs_bytes_buffer_t encoded = {f->jpeg, MAX_DATA, 0, 0};
    evtest_reset(0);
    if (esp_vision_libs_jpeg_encode_into(&initial, 70, ESP_VISION_LIBS_JPEG_AUTO, &encoded)) {
        abort();
    }
    f->encoded = (esp_vision_libs_bytes_view_t) {
        f->jpeg, encoded.size_bytes
    };
    for (int i = 0; i < AREA; i++) {
        f->bins[f->input[i]] += 1.0f / AREA;
    }
    for (int i = 0; i < 256; i++) {
        f->palette[i] = i * 253;
    }

    unsigned failed = 0;
    for (control_t op = 0; op < OP_COUNT; op++) {
        failed += !measure(op, f);
    }
    free(f);
    evtest_reset(1);
    printf("SW_END cases=%d failed=%u\n", OP_COUNT, failed);
    if (failed) {
        abort();
    }
}
