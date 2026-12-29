/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_contract.h"
#include "image_fixture_memory.h"
#include "esp_vision_libs/image/transform.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/math.h"
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/statistics.h"
#include "esp_vision_libs/task/blob.h"
#include "esp_vision_libs/task/geometry.h"
#include "esp_vision_libs/task/tag.h"
#include "esp_vision_libs/task/template.h"
#include "esp_vision_libs/task/barcode.h"
#include "evl_imlib_platform.h"
#include "host_port.h"
#include <float.h>
#include <stdio.h>
#include <string.h>
static void geometry_failure_cleanup(esp_vision_libs_context_t *context)
{
    if (!*context) {
        return;
    }
    const esp_vision_libs_status_t status = esp_vision_libs_context_destroy(context);
    if (status != ESP_VISION_LIBS_OK) {
        printf("S2_GEOMETRY_CLEANUP_FAIL status=%d\n", (int)status);
    }
    *context = NULL;
}
#define CHECK(c) do { if (!(c)) { printf("S2_GEOMETRY_FAIL %s:%d %s\n", __FILE__, __LINE__, #c); geometry_failure_cleanup(&context); return 1; } } while (0)
#define OK(c) do { esp_vision_libs_status_t check_status = (c); if (check_status != ESP_VISION_LIBS_OK) { printf("S2_STATUS %s:%d status=%d\n", __FILE__, __LINE__, (int)check_status); } CHECK(check_status == ESP_VISION_LIBS_OK); } while (0)
static size_t lit(const uint8_t *pixels, size_t count)
{
    size_t result = 0;
    for (size_t i = 0; i < count; ++i) {
        result += pixels[i] != 0;
    }
    return result;
}
int vision_libs_s2_geometry_contract(void)
{
    esp_vision_libs_context_config_t limits = {0};
    limits.workspace_internal_bytes = 262144;
    limits.persistent_internal_limit = 524288;
    limits.total_peak_internal_limit = 1048576;
    esp_vision_libs_context_t context = NULL;
    s2_image_fixture_memory(&limits);
    OK(esp_vision_libs_context_create(&limits, &context));
    uint8_t pixels[32 * 32] = {0}, filtered[32 * 32];
    esp_vision_libs_image_buffer_t image = {pixels, sizeof(pixels), 32, 32, 32, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_draw_config_t white = {{255, 255, 255}, 1, true};
    const esp_vision_libs_circle_geometry_t circle = {16, 16, 5};
    OK(esp_vision_libs_draw_circle(context, &image, &circle, &white));
    CHECK(pixels[16 * 32 + 16] == 255 && pixels[0] == 0 && lit(pixels, sizeof(pixels)) > 40);
    memset(pixels, 0, sizeof(pixels));
    const esp_vision_libs_ellipse_geometry_t ellipse = {16, 16, 6, 3, 0};
    OK(esp_vision_libs_draw_ellipse(context, &image, &ellipse, &white));
    CHECK(pixels[16 * 32 + 16] == 255 && pixels[0] == 0 && lit(pixels, sizeof(pixels)) > 20);
    memset(pixels, 0, sizeof(pixels));
    const esp_vision_libs_text_config_t font = {{255, 255, 255}, 1, 0, 0, true, 0, 0, false, false, false, false};
    const uint8_t text[] = {'A'};
    OK(esp_vision_libs_draw_text(context, &image, (esp_vision_libs_point_t) {
        0, 0
    }, (esp_vision_libs_bytes_view_t) {
        text, 1
    }, &font));
    CHECK(lit(pixels, sizeof(pixels)) > 0 && pixels[31 * 32 + 31] == 0);
    // Compare every printable ASCII glyph against the mirrored scalar path.
    // Left/top clipping and zoom four also cover the last visible row.
    for (unsigned zoom = 1; zoom <= 4; ++zoom) {
        esp_vision_libs_text_config_t style = font;
        style.scale = (float)zoom;
        for (uint8_t ch = 32; ch <= 126; ++ch) {
            uint8_t ordinary[32 * 40], mirrored[32 * 40];
            memset(ordinary, 37, sizeof(ordinary));
            memset(mirrored, 37, sizeof(mirrored));
            esp_vision_libs_image_buffer_t target = {ordinary, sizeof(ordinary), 32, 40, 32, ESP_VISION_LIBS_GRAY8};
            const esp_vision_libs_bytes_view_t label = {&ch, 1};
            style.char_hmirror = false;
            OK(esp_vision_libs_draw_text(context, &target, (esp_vision_libs_point_t) {
                -1, -2
            }, label, &style));
            target.data = mirrored;
            style.char_hmirror = true;
            OK(esp_vision_libs_draw_text(context, &target, (esp_vision_libs_point_t) {
                0, 0
            }, label, &style));
            for (int y = 0; y < 40; ++y) {
                for (int x = 0; x < 32; ++x) {
                    const int mx = (int)(8 * zoom) - 2 - x;
                    const int my = y + 2;
                    const int expected = mx >= 0 && my < 40 ? mirrored[my * 32 + mx] : 37;
                    CHECK(ordinary[y * 32 + x] == expected);
                }
            }
        }
    }
    memcpy(filtered, pixels, sizeof(pixels));
    const esp_vision_libs_point_t origin = {0, 0};
    const esp_vision_libs_bytes_view_t empty = {NULL, 0};
    esp_vision_libs_text_config_t extreme = font;
    extreme.scale = FLT_MAX;
    extreme.string_hmirror = true;
    OK(esp_vision_libs_draw_text(context, &image, origin, empty, &extreme));
    extreme.string_hmirror = false;
    extreme.string_vflip = true;
    OK(esp_vision_libs_draw_text(context, &image, origin, empty, &extreme));
    const esp_vision_libs_bytes_view_t nonempty = {text, sizeof(text)};
    CHECK(esp_vision_libs_draw_text(context, &image, origin, nonempty, &extreme) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    --image.capacity_bytes;
    CHECK(evl_imlib_try_lock());
    const esp_vision_libs_status_t text_busy = esp_vision_libs_draw_text(context, &image, origin, empty, &extreme);
    evl_imlib_unlock();
    CHECK(text_busy == ESP_VISION_LIBS_BUSY);
    CHECK(esp_vision_libs_draw_text(context, &image, origin, empty, &extreme) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    ++image.capacity_bytes;
    CHECK(memcmp(pixels, filtered, sizeof(pixels)) == 0);
    const esp_vision_libs_marker_config_t marker = {{{255, 255, 255}, 1, false}, 5};
    memset(pixels, 0, sizeof(pixels));
    OK(esp_vision_libs_draw_cross(context, &image, (esp_vision_libs_point_t) {
        16, 16
    }, &marker));
    CHECK(pixels[16 * 32 + 16] == 255 && lit(pixels, sizeof(pixels)) >= 9);
    memset(pixels, 0, sizeof(pixels));
    const esp_vision_libs_segment_t arrow = {{5, 16}, {25, 16}};
    OK(esp_vision_libs_draw_arrow(context, &image, &arrow, &marker));
    CHECK(pixels[16 * 32 + 15] == 255 && lit(pixels, sizeof(pixels)) >= 20);
    memset(pixels, 0, sizeof(pixels));
    const esp_vision_libs_point_t points[] = {{4, 4}, {20, 4}, {20, 20}};
    OK(esp_vision_libs_draw_polyline(context, &image, points, 3, &marker));
    CHECK(pixels[4 * 32 + 10] == 255 && pixels[10 * 32 + 20] == 255);
    memset(pixels, 0, sizeof(pixels));
    const esp_vision_libs_draw_keypoint_t keypoint = {16, 16, 0};
    OK(esp_vision_libs_draw_keypoints(context, &image, &keypoint, 1, &marker));
    CHECK(lit(pixels, sizeof(pixels)) > 0 && pixels[0] == 0);
    memset(pixels, 255, sizeof(pixels));
    OK(esp_vision_libs_image_mask_circle(context, &image, &circle));
    CHECK(pixels[16 * 32 + 16] == 255 && pixels[0] == 0 && pixels[16 * 32 + 25] == 0);
    memset(pixels, 255, sizeof(pixels));
    OK(esp_vision_libs_image_mask_ellipse(context, &image, &ellipse));
    CHECK(pixels[16 * 32 + 16] == 255 && pixels[0] == 0 && pixels[25 * 32 + 16] == 0);
    memset(pixels, 0, sizeof(pixels));
    const uint8_t patch[] = {0, 85, 170, 255};
    const esp_vision_libs_image_view_t patch_image = {patch, 4, 2, 2, 2, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_operand_t operand = {ESP_VISION_LIBS_OPERAND_IMAGE, &patch_image, {0, 0, 0}};
    esp_vision_libs_transform_config_t transform = {0};
    transform.x_scale = transform.y_scale = 1;
    transform.interpolation = ESP_VISION_LIBS_NEAREST;
    transform.rgb_channel = -1;
    transform.alpha = 255;
    OK(esp_vision_libs_draw_image(context, &image, &operand, (esp_vision_libs_point_t) {
        1, 1
    }, NULL, &transform));
    CHECK(pixels[33] == 0 && pixels[34] == 85 && pixels[65] == 170 && pixels[66] == 255);
    memset(pixels, 0, sizeof(pixels));
    const esp_vision_libs_image_view_t source = {pixels, sizeof(pixels), 32, 32, 32, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t destination = {filtered, sizeof(filtered), 32, 32, 32, ESP_VISION_LIBS_GRAY8};
    for (unsigned method = 0; method < 2; ++method) {
        const esp_vision_libs_edges_config_t edge = {(esp_vision_libs_edge_method_t)method, 20, 40};
        OK(esp_vision_libs_image_edges(context, &source, NULL, &edge, &destination));
        CHECK(lit(filtered, sizeof(filtered)) == 0);
    }
    for (size_t y = 0; y < 32; ++y) {
        pixels[y * 32 + 8] = 255;
    }
    const esp_vision_libs_threshold_t threshold = {{200, 0, 0}, {255, 0, 0}};
    const esp_vision_libs_regression_config_t regression = {{&threshold, 1, false}, 1, 1, 0, 0, false};
    esp_vision_libs_regression_result_t line = {0};
    OK(esp_vision_libs_image_regression(context, &source, NULL, &regression, &line));
    CHECK(line.valid && line.line.segment.p1.x == 8 && line.line.segment.p2.x == 8);

    // Step two alternates sample lanes in odd/even rows, even for an offset ROI.
    _Alignas(4) uint8_t aligned_line[12 * 12] = {0};
    for (size_t y = 0; y < 12; ++y) {
        aligned_line[y * 12] = 255; // Outside ROI, inside the first packed word.
        aligned_line[y * 12 + 5] = 240;
        aligned_line[y * 12 + 9] = 255; // Outside ROI, inside the last packed word.
    }
    const esp_vision_libs_image_view_t stride_source = {aligned_line, sizeof(aligned_line), 12, 12, 12, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_rect_t stride_roi = {1, 1, 8, 10};
    const esp_vision_libs_threshold_t overlapping[] = {{{240, 0, 0}, {255, 0, 0}}, {{240, 0, 0}, {240, 0, 0}}};
    esp_vision_libs_regression_config_t stride_config = {{overlapping, 2, false}, 2, 1, 0, 0, false};
    for (unsigned robust = 0; robust <= 1; ++robust) {
        stride_config.robust = robust;
        OK(esp_vision_libs_image_regression(context, &stride_source, &stride_roi, &stride_config, &line));
        CHECK(line.valid && line.line.segment.p1.x == 5 && line.line.segment.p2.x == 5);
        CHECK(line.line.segment.p1.y == 1 && line.line.segment.p2.y == 10);
    }
    /* Geometry is int32 in the public contract, and a stroke outside the
     * viewport can still overlap it. Neither case may silently disappear. */
    uint8_t clipped[16] = {0};
    esp_vision_libs_image_buffer_t small = {clipped, sizeof(clipped), 4, 4, 4, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_draw_config_t stroke = {{255, 255, 255}, 3, false};
    const esp_vision_libs_segment_t outside = {{0, -1}, {3, -1}};
    OK(esp_vision_libs_draw_line(context, &small, &outside, &stroke));
    for (size_t x = 0; x < 4; ++x) {
        CHECK(clipped[x] == 255);
    }
    memset(clipped, 0, sizeof(clipped));
    const esp_vision_libs_circle_geometry_t huge_circle = {0, 0, 40000};
    stroke.fill = true; stroke.thickness = 1;
    OK(esp_vision_libs_draw_circle(context, &small, &huge_circle, &stroke));
    for (size_t i = 0; i < sizeof(clipped); ++i) {
        CHECK(clipped[i] == 255);
    }
    memset(clipped, 0, sizeof(clipped));
    const esp_vision_libs_segment_t wide_line = {{-40000, 2}, {40000, 2}};
    OK(esp_vision_libs_draw_line(context, &small, &wide_line, &stroke));
    for (size_t i = 0; i < sizeof(clipped); ++i) {
        CHECK(clipped[i] == (i / 4 == 2 ? 255 : 0));
    }
    const esp_vision_libs_circle_geometry_t extreme_circle = {0, 0, INT32_MAX};
    memset(clipped, 0, sizeof(clipped));
    OK(esp_vision_libs_draw_circle(context, &small, &extreme_circle, &stroke));
    for (size_t i = 0; i < sizeof(clipped); ++i) {
        CHECK(clipped[i] == 255);
    }
    const esp_vision_libs_ellipse_geometry_t extreme_ellipse = {0, 0, INT32_MAX, INT32_MAX, 31.0f};
    memset(clipped, 0, sizeof(clipped));
    OK(esp_vision_libs_draw_ellipse(context, &small, &extreme_ellipse, &stroke));
    for (size_t i = 0; i < sizeof(clipped); ++i) {
        CHECK(clipped[i] == 255);
    }
    stroke.thickness = UINT32_MAX;
    memset(clipped, 0, sizeof(clipped));
    OK(esp_vision_libs_draw_line(context, &small, &wide_line, &stroke));
    for (size_t i = 0; i < sizeof(clipped); ++i) {
        CHECK(clipped[i] == 255);
    }
    const esp_vision_libs_marker_config_t extreme_marker = {{{255, 255, 255}, 1, false}, UINT32_MAX};
    memset(clipped, 0, sizeof(clipped));
    OK(esp_vision_libs_draw_cross(context, &small, (esp_vision_libs_point_t) {
        2, 2
    }, &extreme_marker));
    for (size_t i = 0; i < sizeof(clipped); ++i) {
        CHECK(clipped[i] == (i / 4 == 2 || i % 4 == 2 ? 255 : 0));
    }
    const uint8_t pair[] = {10, 20};
    const esp_vision_libs_image_view_t pair_view = {pair, sizeof(pair), 2, 1, 2, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_operand_t pair_operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &pair_view};
    uint8_t one = 0;
    esp_vision_libs_image_buffer_t one_output = {&one, 1, 1, 1, 1, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_transform_config_t scaled = {0};
    scaled.x_scale = 100000;
    scaled.y_scale = 1;
    scaled.interpolation = ESP_VISION_LIBS_NEAREST;
    scaled.rgb_channel = -1;
    scaled.alpha = 255;
    OK(esp_vision_libs_draw_image(context, &one_output, &pair_operand,
    (esp_vision_libs_point_t) {
        -100000, 0
    }, NULL, &scaled));
    CHECK(one == 20);
    static uint8_t large_output[32767];
    memset(large_output, 0xa5, sizeof(large_output));
    esp_vision_libs_image_buffer_t large = {large_output, sizeof(large_output), 32767, 1, 32767, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t single = {pair, 1, 1, 1, 1, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_operand_t single_operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &single};
    scaled.aspect = ESP_VISION_LIBS_ASPECT_IGNORE;
    CHECK(evl_imlib_try_lock());
    const esp_vision_libs_status_t large_status = esp_vision_libs_draw_image(context, &large, &single_operand,
    (esp_vision_libs_point_t) {
        0, 0
    }, NULL, &scaled);
    evl_imlib_unlock();
    CHECK(large_status == ESP_VISION_LIBS_INVALID_ARGUMENT && large_output[0] == 0xa5);
    scaled.alpha = 0;
    CHECK(esp_vision_libs_draw_image(context, &large, &single_operand,
    (esp_vision_libs_point_t) {
        0, 0
    }, NULL, &scaled) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    const uint8_t four[] = {10, 20, 30, 40};
    const esp_vision_libs_image_view_t four_view = {four, sizeof(four), 4, 1, 4, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_operand_t four_operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &four_view};
    const esp_vision_libs_rect_t one_roi = {1, 0, 1, 1};
    scaled.aspect = ESP_VISION_LIBS_ASPECT_EXPLICIT;
    scaled.alpha = 255;
    scaled.x_scale = 300000000.0f;
    one = 0;
    OK(esp_vision_libs_draw_image(context, &one_output, &four_operand,
    (esp_vision_libs_point_t) {
        0, 0
    }, &one_roi, &scaled));
    CHECK(one == 20);
    const uint8_t square[] = {255, 255, 255, 255};
    const esp_vision_libs_image_view_t square_view = {square, sizeof(square), 2, 2, 2, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_operand_t square_operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &square_view};
    scaled.x_scale = 131072.0f;
    scaled.y_scale = 0.75f;
    scaled.interpolation = ESP_VISION_LIBS_AREA;
    one = 0xa5;
    CHECK(evl_imlib_try_lock());
    const esp_vision_libs_status_t zero_area = esp_vision_libs_draw_image(context, &one_output, &square_operand,
    (esp_vision_libs_point_t) {
        0, 0
    }, NULL, &scaled);
    scaled.y_scale = 1;
    const esp_vision_libs_status_t nearest_fallback = esp_vision_libs_draw_image(context, &one_output, &square_operand,
    (esp_vision_libs_point_t) {
        0, 0
    }, NULL, &scaled);
    evl_imlib_unlock();
    CHECK(zero_area == ESP_VISION_LIBS_INVALID_ARGUMENT && nearest_fallback == ESP_VISION_LIBS_BUSY && one == 0xa5);
    scaled.x_scale = 65536.0f;
    scaled.y_scale = 0.75f;
    OK(esp_vision_libs_draw_image(context, &one_output, &square_operand,
    (esp_vision_libs_point_t) {
        0, 0
    }, NULL, &scaled));
    /* The retained two-stage AREA rounding yields 170 for this tiny coverage. */
    CHECK(one == 170);
    scaled.x_scale = 131072.0f;
    scaled.alpha = 0;
    CHECK(evl_imlib_try_lock());
    const esp_vision_libs_status_t zero_alpha = esp_vision_libs_draw_image(context, &one_output, &square_operand,
    (esp_vision_libs_point_t) {
        0, 0
    }, NULL, &scaled);
    evl_imlib_unlock();
    CHECK(zero_alpha == ESP_VISION_LIBS_BUSY && one == 170);
    scaled.alpha = 255;
    scaled.y_scale = 0.75f;
    one_output.format = ESP_VISION_LIBS_BAYER_BGGR8;
    CHECK(esp_vision_libs_draw_image(context, &one_output, &square_operand,
    (esp_vision_libs_point_t) {
        0, 0
    }, NULL, &scaled) == ESP_VISION_LIBS_UNSUPPORTED);
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_GEOMETRY_PASS");
    return 0;
}

#include "qr_fixture.h"

typedef struct {
    void *items;
    size_t items_capacity;
    uint8_t *payload;
    size_t payload_capacity;
    size_t items_bytes, payload_bytes;
    unsigned calls;
    bool fail;
    esp_vision_libs_context_t context;
    esp_vision_libs_status_t nested_status;
} feature_storage_t;

static esp_vision_libs_status_t reserve_feature(void *user, size_t items_bytes, size_t items_alignment,
                                                size_t payload_bytes, esp_vision_libs_result_storage_t *out)
{
    feature_storage_t *storage = user;
    ++storage->calls;
    storage->items_bytes = items_bytes;
    storage->payload_bytes = payload_bytes;
    if (storage->context) {
        esp_vision_libs_memory_info_t info;
        storage->nested_status = esp_vision_libs_context_get_memory_info(storage->context, &info);
    }
    if (!items_alignment || (items_alignment & (items_alignment - 1))) {
        return ESP_VISION_LIBS_CALLBACK_ERROR;
    }
    out->items = storage->items;
    out->items_capacity_bytes = storage->items_capacity;
    if (storage->fail) {
        return ESP_VISION_LIBS_CALLBACK_ERROR;
    }
    if (payload_bytes) {
        out->payload = storage->payload;
        out->payload_capacity_bytes = storage->payload_capacity;
    }
    return ESP_VISION_LIBS_OK;
}

int vision_libs_s2_qr_contract(void)
{
    enum { BORDER = 4, SCALE = 3, SIDE = (21 + BORDER * 2) * SCALE };
    static _Alignas(esp_vision_libs_qrcode_t) uint8_t pixels[SIDE * SIDE];
    memset(pixels, 255, sizeof(pixels));
    for (size_t y = 0; y < 21; ++y) {
        for (size_t x = 0; x < 21; ++x) {
            for (size_t line = 0; line < SCALE; ++line) {
                memset(pixels + ((y + BORDER) * SCALE + line) * SIDE + (x + BORDER) * SCALE,
                       qr_modules[y][x] == '1' ? 0 : 255, SCALE);
            }
        }
    }
    esp_vision_libs_context_config_t limits = {0};
    limits.workspace_internal_bytes = 262144;
    limits.persistent_internal_limit = 524288;
    limits.total_peak_internal_limit = 1048576;
    esp_vision_libs_context_t context = NULL;
    s2_image_fixture_memory(&limits);
    OK(esp_vision_libs_context_create(&limits, &context));
    const esp_vision_libs_image_view_t image = {pixels, sizeof(pixels), SIDE, SIDE, SIDE, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_codes_config_t config = {4, 64};
    esp_vision_libs_qrcode_t items[4];
    uint8_t bytes[64];
    esp_vision_libs_qrcode_buffer_t results = {items, 4, 0, 0};
    esp_vision_libs_bytes_buffer_t payload = {bytes, sizeof(bytes), 0, 0};
    memset(items, 0x6b, sizeof(items));
    memset(bytes, 0x7d, sizeof(bytes));
    uint8_t saved_items[sizeof(items)], saved_bytes[sizeof(bytes)];
    memcpy(saved_items, items, sizeof(items));
    memcpy(saved_bytes, bytes, sizeof(bytes));
    results.count = 2;
    results.required_count = 3;
    payload.size_bytes = 11;
    payload.required_bytes = 13;

    CHECK(evl_imlib_try_lock());
    const esp_vision_libs_status_t busy = esp_vision_libs_find_qrcodes(context, &image, NULL, &config, &results, &payload);
    const bool busy_preserved = results.count == 2 && results.required_count == 3 && payload.size_bytes == 11 && payload.required_bytes == 13;
    results.items = (esp_vision_libs_qrcode_t *)pixels;
    const esp_vision_libs_status_t items_alias = esp_vision_libs_find_qrcodes(context, &image, NULL, &config, &results, &payload);
    evl_imlib_unlock();
    CHECK(items_alias == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(results.count == 2 && results.required_count == 3 && payload.size_bytes == 11 && payload.required_bytes == 13);
    CHECK(busy == ESP_VISION_LIBS_BUSY && busy_preserved);
    results.items = items;
    payload.data = pixels;
    CHECK(esp_vision_libs_find_qrcodes(context, &image, NULL, &config, &results, &payload) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    payload.data = bytes;
    const esp_vision_libs_image_view_t unsupported = {pixels, sizeof(pixels), SIDE / 3, SIDE, SIDE, ESP_VISION_LIBS_RGB888};
    CHECK(esp_vision_libs_find_qrcodes(context, &unsupported, NULL, &config, &results, &payload) == ESP_VISION_LIBS_UNSUPPORTED);
    CHECK(results.count == 2 && results.required_count == 3 && payload.size_bytes == 11 && payload.required_bytes == 13);
    CHECK(memcmp(items, saved_items, sizeof(items)) == 0 && memcmp(bytes, saved_bytes, sizeof(bytes)) == 0);
    OK(esp_vision_libs_find_qrcodes(context, &image, NULL, &config, &results, &payload));
    CHECK(results.count == 1 && results.required_count == 1);
    CHECK(items[0].version == 1 && items[0].mask == 0 && items[0].ecc_level == ESP_VISION_LIBS_ECC_L);
    CHECK(items[0].data_type == ESP_VISION_LIBS_QR_ALPHANUMERIC);
    CHECK(items[0].payload.length == 13 && items[0].payload.offset + 13 <= payload.size_bytes);
    CHECK(memcmp(bytes + items[0].payload.offset, "ESP-VISION S2", 13) == 0);
    results.items = NULL; results.capacity = 0;
    CHECK(esp_vision_libs_find_qrcodes(context, &image, NULL, &config, &results, &payload) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(results.count == 0 && results.required_count == 1 && payload.required_bytes == 13 && payload.size_bytes == 0);

    static uint8_t pair[SIDE * SIDE * 2];
    for (size_t y = 0; y < SIDE; ++y) {
        memcpy(pair + y * SIDE * 2, pixels + y * SIDE, SIDE);
        memcpy(pair + y * SIDE * 2 + SIDE, pixels + y * SIDE, SIDE);
    }
    const esp_vision_libs_image_view_t two_codes = {pair, sizeof(pair), SIDE * 2, SIDE, SIDE * 2, ESP_VISION_LIBS_GRAY8};
    feature_storage_t storage = {.items = items, .items_capacity = sizeof(items),
                                 .payload = bytes, .payload_capacity = sizeof(bytes), .fail = true
                                };
    const esp_vision_libs_result_allocator_t allocator = {reserve_feature, &storage};
    results = (esp_vision_libs_qrcode_buffer_t) {
        0
    };
    payload = (esp_vision_libs_bytes_buffer_t) {
        0
    };
    CHECK(esp_vision_libs_find_qrcodes_with_allocator(context, &two_codes, NULL, &config,
                                                      &allocator, &results, &payload) == ESP_VISION_LIBS_CALLBACK_ERROR);
    CHECK(storage.calls == 1 && !results.count && !payload.size_bytes);
    CHECK(storage.items_bytes == 2 * sizeof(*items) && storage.payload_bytes == 26);
    storage.fail = false;
    storage.context = context;
#ifdef EVL_FEATURE_TEST_HOOKS
    unsigned scans = test_port_feature_scans();
#endif
    OK(esp_vision_libs_find_qrcodes_with_allocator(context, &two_codes, NULL, &config, &allocator, &results, &payload));
    CHECK(storage.calls == 2 && results.items == items && payload.data == bytes);
    CHECK(storage.nested_status == ESP_VISION_LIBS_BUSY);
    storage.context = NULL;
#ifdef EVL_FEATURE_TEST_HOOKS
    CHECK(test_port_feature_scans() == scans + 1);
#endif
    CHECK(results.count == 2 && results.required_count == 2 && payload.size_bytes == 26);
    CHECK(items[0].box.x != items[1].box.x && items[0].payload.offset != items[1].payload.offset);
    for (size_t i = 0; i < results.count; ++i) {
        CHECK(items[i].payload.length == 13 && items[i].payload.offset <= 13);
        CHECK(memcmp(bytes + items[i].payload.offset, "ESP-VISION S2", 13) == 0);
    }
    results = (esp_vision_libs_qrcode_buffer_t) {
        0
    };
    payload = (esp_vision_libs_bytes_buffer_t) {
        0
    };
    const esp_vision_libs_codes_config_t small = {4, 13};
    CHECK(esp_vision_libs_find_qrcodes_with_allocator(context, &two_codes, NULL, &small,
                                                      &allocator, &results, &payload) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(storage.calls == 2 && !results.count && results.required_count == 2 && payload.required_bytes == 26);
    results = (esp_vision_libs_qrcode_buffer_t) {
        0
    };
    payload = (esp_vision_libs_bytes_buffer_t) {
        0
    };
    storage.items = pair;
    CHECK(esp_vision_libs_find_qrcodes_with_allocator(context, &two_codes, NULL, &config, &allocator, &results, &payload)
          == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(storage.calls == 3 && !results.items && !payload.data && !results.required_count && !payload.required_bytes);
    storage.items = items;
    storage.payload_capacity = 25;
    CHECK(esp_vision_libs_find_qrcodes_with_allocator(context, &two_codes, NULL, &config, &allocator, &results, &payload)
          == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(storage.calls == 4 && !results.items && !payload.data && results.required_count == 2 && payload.required_bytes == 26);
    results = (esp_vision_libs_qrcode_buffer_t) {
        0
    };
    payload = (esp_vision_libs_bytes_buffer_t) {
        0
    };
    memset(pixels, 255, sizeof(pixels));
    OK(esp_vision_libs_find_qrcodes_with_allocator(context, &image, NULL, &config, &allocator, &results, &payload));
    CHECK(storage.calls == 4 && !results.count && !payload.size_bytes && !results.items && !payload.data);
    for (size_t y = 0; y < 21; ++y) {
        for (size_t x = 0; x < 21; ++x) {
            for (size_t dy = 0; dy < SCALE; ++dy) {
                memset(pixels + ((y + BORDER) * SCALE + dy) * SIDE + (x + BORDER) * SCALE,
                       qr_binary_modules[y][x] == '1' ? 0 : 255, SCALE);
            }
        }
    }
    storage.payload_capacity = 3;
    OK(esp_vision_libs_find_qrcodes_with_allocator(context, &image, NULL, &config, &allocator, &results, &payload));
    CHECK(storage.calls == 5 && results.count == 1 && items[0].data_type == ESP_VISION_LIBS_QR_BINARY);
    CHECK(items[0].payload.offset == 0 && items[0].payload.length == 3 && payload.size_bytes == 3);
    CHECK(memcmp(payload.data, "A\0B", 3) == 0);
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_QR_PASS");
    return 0;
}

static int circle_peak_memory_contract(void)
{
    enum { WIDTH = 160, HEIGHT = 120 };
    static _Alignas(esp_vision_libs_circle_t) uint8_t pixels[WIDTH * HEIGHT];
    memset(pixels, 0, sizeof(pixels));
    for (int y = 15; y <= 59; y++) {
        for (int x = 11; x <= 65; x++) {
            if (x < 14 || x > 62 || y < 18 || y > 57) {
                pixels[y * WIDTH + x] = 220;
            }
        }
    }
    for (int y = 34; y < 76; y++) {
        for (int x = 85; x < 127; x++) {
            int distance = (x - 106) * (x - 106) + (y - 55) * (y - 55);
            if (distance >= 18 * 18 && distance <= 20 * 20) {
                pixels[y * WIDTH + x] = 255;
            }
        }
    }
    static const esp_vision_libs_circle_t expected[] = {
        {{105, 90, 17}, 1021}, {{135, 31, 19}, 1191}, {{59, 38, 20}, 1760},
        {{44, 38, 20}, 2114}, {{106, 59, 20}, 2062}, {{69, 37, 19}, 1143},
        {{107, 19, 19}, 1020}, {{87, 91, 19}, 1143}, {{106, 48, 20}, 1592},
        {{123, 91, 19}, 1141}, {{77, 27, 21}, 1082}, {{25, 38, 21}, 1990},
        {{67, 60, 21}, 1020}, {{77, 83, 21}, 1082}, {{134, 83, 21}, 1082},
    };
    const esp_vision_libs_context_config_t limits = {
        .workspace_psram_bytes = 256 * 1024,
        .persistent_internal_limit = 4096, .total_peak_internal_limit = 4096,
        .persistent_psram_limit = 384 * 1024, .total_peak_psram_limit = 512 * 1024,
    };
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&limits, &context));
    esp_vision_libs_memory_info_t before;
    OK(esp_vision_libs_context_get_memory_info(context, &before));
    const esp_vision_libs_image_view_t image = {pixels, sizeof(pixels), WIDTH, HEIGHT, WIDTH, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_circles_config_t config = {2, 1, 1000, 10, 10, 10, 17, 22, 2, 64};
    const size_t expected_count = sizeof(expected) / sizeof(*expected);
    esp_vision_libs_circle_t circles[sizeof(expected) / sizeof(*expected)];
    memset(circles, 0x5a, sizeof(circles));
    esp_vision_libs_circle_buffer_t out = {(esp_vision_libs_circle_t *)pixels, expected_count, 7, 8};
    CHECK(esp_vision_libs_find_circles(context, &image, NULL, &config, &out) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(out.count == 7 && out.required_count == 8);
    out.items = circles;
    out.capacity = expected_count - 1;
    CHECK(esp_vision_libs_find_circles(context, &image, NULL, &config, &out) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(out.count == 0 && out.required_count == expected_count);
    for (const uint8_t *p = (const void *)circles; p < (const uint8_t *)circles + sizeof(circles); p++) {
        CHECK(*p == 0x5a);
    }
    const esp_vision_libs_result_allocator_t invalid = {0};
    esp_vision_libs_circle_buffer_t allocated = {0};
    CHECK(esp_vision_libs_find_circles_with_allocator(context, &image, NULL, &config, &invalid, &allocated) ==
          ESP_VISION_LIBS_INVALID_ARGUMENT);
    feature_storage_t storage = {.items = (uint8_t *)circles + 1, .items_capacity = sizeof(circles)};
    const esp_vision_libs_result_allocator_t allocator = {reserve_feature, &storage};
    CHECK(esp_vision_libs_find_circles_with_allocator(context, &image, NULL, &config, &allocator, &allocated) ==
          ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(!allocated.items && !allocated.count && !allocated.required_count);
    storage.items = circles;
    OK(esp_vision_libs_find_circles_with_allocator(context, &image, NULL, &config, &allocator, &allocated));
    CHECK(storage.calls == 2 && allocated.items == circles && allocated.count == expected_count);
    out.capacity = expected_count;
    OK(esp_vision_libs_find_circles(context, &image, NULL, &config, &out));
    CHECK(out.count == expected_count && out.required_count == expected_count);
    for (size_t i = 0; i < out.count; i++) {
        CHECK(circles[i].circle.x == expected[i].circle.x &&
              circles[i].circle.y == expected[i].circle.y &&
              circles[i].circle.radius == expected[i].circle.radius &&
              circles[i].magnitude == expected[i].magnitude);
    }
    esp_vision_libs_circles_config_t extreme = config;
    extreme.threshold = UINT32_MAX;
    extreme.x_stride = UINT32_MAX;
    extreme.y_stride = UINT32_MAX;
    OK(esp_vision_libs_find_circles(context, &image, NULL, &extreme, &out));
    CHECK(out.count == 0 && out.required_count == 0);
    esp_vision_libs_memory_info_t after;
    OK(esp_vision_libs_context_get_memory_info(context, &after));
    CHECK(after.owned_internal_current == before.owned_internal_current &&
          after.owned_psram_current == before.owned_psram_current);
    OK(esp_vision_libs_context_destroy(&context));

    // Leave enough PSRAM for the accumulator but force peak-array growth to fail.
    esp_vision_libs_context_config_t tight = limits;
    tight.persistent_psram_limit = limits.workspace_psram_bytes + 256;
    tight.total_peak_psram_limit = limits.workspace_psram_bytes + 4096;
    OK(esp_vision_libs_context_create(&tight, &context));
    OK(esp_vision_libs_context_get_memory_info(context, &before));
    CHECK(esp_vision_libs_find_circles(context, &image, NULL, &config, &out) == ESP_VISION_LIBS_NO_MEMORY);
    CHECK(out.count == 0 && out.required_count == 0);
    OK(esp_vision_libs_context_get_memory_info(context, &after));
    CHECK(after.owned_internal_current == before.owned_internal_current &&
          after.owned_psram_current == before.owned_psram_current);
    OK(esp_vision_libs_context_destroy(&context));
    return 0;
}

static bool same_lines(const esp_vision_libs_line_buffer_t *results, const esp_vision_libs_line_t *expected,
                       size_t count)
{
    if (results->count != count || results->required_count != count) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        const esp_vision_libs_line_t *a = &results->items[i], *b = &expected[i];
        if (a->segment.p1.x != b->segment.p1.x || a->segment.p1.y != b->segment.p1.y ||
                a->segment.p2.x != b->segment.p2.x || a->segment.p2.y != b->segment.p2.y ||
                a->magnitude != b->magnitude || a->theta_degrees != b->theta_degrees || a->rho != b->rho) {
            return false;
        }
    }
    return true;
}

static bool reserved_line_results_match(esp_vision_libs_context_t context, bool segments,
                                        const esp_vision_libs_image_view_t *image, const void *config,
                                        const esp_vision_libs_line_t *expected, size_t count)
{
    esp_vision_libs_line_t lines[32];
    feature_storage_t storage = {.items = lines, .items_capacity = sizeof(lines)};
    const esp_vision_libs_result_allocator_t allocator = {reserve_feature, &storage};
    esp_vision_libs_line_buffer_t results = {0};
    const esp_vision_libs_status_t status = !segments ?
                                            esp_vision_libs_find_lines_with_allocator(context, image, NULL, config, true, &allocator, &results) :
                                            esp_vision_libs_find_line_segments_with_allocator(context, image, NULL, config, true, &allocator, &results);
    if (status != ESP_VISION_LIBS_OK || storage.calls != 1 ||
            storage.items_bytes != count * sizeof(*lines) || results.items != lines) {
        return false;
    }
    return same_lines(&results, expected, count);
}

static bool legacy_line_detectors_match(esp_vision_libs_context_t context)
{
    enum {WIDTH = 160, HEIGHT = 120};
    uint8_t scene[WIDTH * HEIGHT] = {0};
    for (int y = 15; y <= 59; ++y) {
        for (int x = 11; x <= 65; ++x) {
            if (x < 14 || x > 62 || y < 18 || y > 57) {
                scene[y * WIDTH + x] = 220;
            }
        }
    }
    for (int y = 35; y <= 75; ++y) {
        for (int x = 86; x <= 126; ++x) {
            int dx = x - 106, dy = y - 55;
            int squared = dx * dx + dy * dy;
            if (squared >= 18 * 18 && squared <= 20 * 20) {
                scene[y * WIDTH + x] = 255;
            }
        }
    }
    const esp_vision_libs_image_view_t image = {scene, sizeof(scene), WIDTH, HEIGHT, WIDTH, ESP_VISION_LIBS_GRAY8};
    /* Ordered Python results from the 2026.11.14 firmware for this exact scene. */
    static const esp_vision_libs_line_t expected_hough[] = {
        {{{58, 0}, {126, 119}}, 1617, 150, -50},
        {{{19, 0}, {159, 94}}, 1713, 124, -11},
        {{{12, 0}, {12, 119}}, 8690, 0, 12},
        {{{0, 33}, {159, 100}}, 1530, 113, 30},
        {{{76, 0}, {76, 119}}, 4677, 0, 76},
        {{{0, 72}, {159, 66}}, 2422, 88, 72},
        {{{112, 0}, {49, 119}}, 1470, 28, 99},
        {{{159, 1}, {88, 119}}, 1655, 31, 137},
        {{{126, 0}, {118, 119}}, 2040, 4, 126},
    };
    static const esp_vision_libs_line_t expected_edl[] = {
        {{{100, 38}, {111, 38}}, 767, 90, 38},
        {{{121, 45}, {112, 38}}, 750, 128, -39},
        {{{103, 72}, {116, 70}}, 755, 81, 87},
        {{{86, 50}, {93, 39}}, 738, 32, 99},
        {{{122, 42}, {111, 35}}, 738, 122, -29},
        {{{93, 71}, {86, 60}}, 738, 148, -41},
        {{{119, 71}, {126, 60}}, 738, 32, 138},
        {{{11, 59}, {64, 60}}, 658, 91, 58},
        {{{17, 57}, {62, 56}}, 658, 89, 58},
    };
    const esp_vision_libs_lines_config_t hough = {2, 1, 1000, 25, 25, SIZE_MAX};
    const esp_vision_libs_line_segments_config_t edl = {0, 15, 50, SIZE_MAX};
    if (!reserved_line_results_match(context, false, &image, &hough,
                                     expected_hough, sizeof(expected_hough) / sizeof(*expected_hough)) ||
            !reserved_line_results_match(context, true, &image, &edl,
                                         expected_edl, sizeof(expected_edl) / sizeof(*expected_edl))) {
        return false;
    }

    memset(scene, 0, sizeof(scene));
    esp_vision_libs_image_buffer_t canvas = {scene, sizeof(scene), WIDTH, HEIGHT, WIDTH, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_segment_t diagonal = {{16, 16}, {145, 94}};
    const esp_vision_libs_draw_config_t white = {{255, 255, 255}, 3, false};
    static const esp_vision_libs_line_t expected_diagonal[] = {
        {{{145, 95}, {17, 19}}, 767, 121, 7},
        {{{146, 94}, {18, 16}}, 768, 121, 5},
    };
    return esp_vision_libs_draw_line(context, &canvas, &diagonal, &white) == ESP_VISION_LIBS_OK &&
           reserved_line_results_match(context, true, &image, &edl,
                                       expected_diagonal, sizeof(expected_diagonal) / sizeof(*expected_diagonal));
}

#ifndef ESP_PLATFORM
// These private declarations match the AprilTag threshold stage being tested.
struct image_u8 {
    int32_t width, height, stride;
    uint8_t *buf;
};
struct apriltag_detector;
struct apriltag_detector *evl_native_apriltag_detector_create(void);
void evl_native_apriltag_detector_destroy(struct apriltag_detector *detector);
struct image_u8 *evl_native_threshold(struct apriltag_detector *detector, struct image_u8 *image);
void *evl_native_fb_alloc(uint32_t size, int hints);
void evl_native_fb_free(void);

static esp_vision_libs_status_t threshold_tile_contract(evl_imlib_scope_t *scope, void *opaque)
{
    (void)scope;
    (void)opaque;
    static const int sizes[][2] = {{8, 8}, {4, 8}, {8, 4}, {4, 4}, {3, 6}, {6, 3}};
    struct apriltag_detector *detector = evl_native_apriltag_detector_create();
    for (size_t test = 0; test < sizeof(sizes) / sizeof(*sizes); ++test) {
        const int width = sizes[test][0], height = sizes[test][1];
        uint8_t source[64];
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                source[y * width + x] = ((x + y) & 1) ? 255 : 0;
            }
        }
        // Reuse dirty scratch. Unwritten corner statistics must not inherit it.
        memset(evl_native_fb_alloc(512, 0), 0x33, 512);
        evl_native_fb_free();
        struct image_u8 view = {width, height, width, source};
        const struct image_u8 *binary = evl_native_threshold(detector, &view);
        bool equal = true;
        for (int i = 0; i < width * height; ++i) {
            const uint8_t expected = width < 4 || height < 4 ? 127 : source[i];
            equal &= binary->buf[i] == expected;
        }
        evl_native_fb_free();
        evl_native_fb_free();
        if (!equal) {
            printf("APRILTAG_THRESHOLD_TILE_FAIL %dx%d\n", width, height);
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
    }
    evl_native_apriltag_detector_destroy(detector);
    return ESP_VISION_LIBS_OK;
}

static int legacy_rectangles_contract(size_t workspace_bytes)
{
    enum { WIDTH = 160, HEIGHT = 120 };
    static uint8_t pixels[WIDTH * HEIGHT];
    for (int y = 15; y <= 59; ++y) {
        for (int x = 11; x <= 65; ++x) {
            if (x < 14 || x > 62 || y < 18 || y > 57) {
                pixels[y * WIDTH + x] = 220;
            }
        }
    }
    for (int y = 34; y < 76; ++y) {
        for (int x = 85; x < 127; ++x) {
            const int squared = (x - 106) * (x - 106) + (y - 55) * (y - 55);
            if (squared >= 18 * 18 && squared <= 20 * 20) {
                pixels[y * WIDTH + x] = 255;
            }
        }
    }
    const esp_vision_libs_context_config_t limits = {
        .workspace_internal_bytes = workspace_bytes,
        .persistent_internal_limit = 512 * 1024,
        .total_peak_internal_limit = 1024 * 1024,
    };
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&limits, &context));
    OK(evl_native_execute(context, threshold_tile_contract, NULL));
    const esp_vision_libs_image_view_t image = {pixels, sizeof(pixels), WIDTH, HEIGHT, WIDTH, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_rectangles_config_t config = {1000, 4};
    esp_vision_libs_rectangle_t rectangles[4];
    feature_storage_t storage = {.items = rectangles, .items_capacity = sizeof(rectangles)};
    const esp_vision_libs_rect_t roi = {0, 0, WIDTH, HEIGHT};
    const esp_vision_libs_result_allocator_t allocator = {reserve_feature, &storage};
    esp_vision_libs_rectangle_buffer_t output = {0};
    OK(esp_vision_libs_find_rectangles_with_allocator(context, &image, &roi, &config, true, &allocator, &output));
    CHECK(output.count == 2 && storage.calls == 1);
    // The cluster hash bucket count depends on the available framebuffer workspace.
    const size_t axis_index = rectangles[0].box.x < rectangles[1].box.x ? 0 : 1;
    const esp_vision_libs_rectangle_t *axis = &rectangles[axis_index];
    const esp_vision_libs_rectangle_t *ring = &rectangles[1 - axis_index];
    CHECK(axis->box.x == 14 && axis->box.y == 18 && axis->box.width == 49 && axis->box.height == 40 &&
          axis->magnitude == 158130);
    const esp_vision_libs_point_t corners[] = {{14, 58}, {63, 58}, {63, 18}, {14, 18}};
    for (size_t i = 0; i < sizeof(corners) / sizeof(*corners); ++i) {
        CHECK(axis->corners[i].x == corners[i].x && axis->corners[i].y == corners[i].y);
    }
    // The fitted quad around the symmetric ring can rotate with float rounding.
    CHECK(ring->box.x >= 82 && ring->box.x <= 90 && ring->box.y >= 30 && ring->box.y <= 40 &&
          ring->box.width >= 35 && ring->box.width <= 46 && ring->box.height >= 35 && ring->box.height <= 46 &&
          ring->magnitude > 50000);
    OK(esp_vision_libs_context_destroy(&context));
    return 0;
}
#endif

int vision_libs_s2_detector_geometry_contract(void)
{
    esp_vision_libs_context_config_t limits = {0};
    limits.workspace_internal_bytes = 65536;
    limits.workspace_psram_bytes = 1024 * 1024;
    limits.persistent_internal_limit = 262144;
    limits.total_peak_internal_limit = 524288;
    limits.persistent_psram_limit = 2 * 1024 * 1024;
    limits.total_peak_psram_limit = 4 * 1024 * 1024;
    esp_vision_libs_context_t context = NULL;
    CHECK(circle_peak_memory_contract() == 0);
#ifndef ESP_PLATFORM
    CHECK(legacy_rectangles_contract(384 * 1024) == 0);
    // A smaller workspace changes the hash traversal order. In this order
    // an invalid edge fit used to suppress both legitimate ring candidates.
    CHECK(legacy_rectangles_contract(300512) == 0);
#endif
    s2_image_fixture_memory(&limits);
    /* Quad thresholding/union-find explicitly request INTERNAL scratch.
     * Preserve the proven 64 KiB reservation for these positive fixtures. */
    limits.workspace_internal_bytes = 65536;
    OK(esp_vision_libs_context_create(&limits, &context));
    uint8_t pixels[64 * 64] = {0};
    const esp_vision_libs_image_view_t image = {pixels, sizeof(pixels), 64, 64, 64, ESP_VISION_LIBS_GRAY8};
    /* Half-covered boundary pixels give EDL a unique gradient maximum;
     * a hard two-level step has a two-pixel Sobel plateau rejected by its
     * deliberately strict nonmaximum suppression. Geometry stays [12,52)^2. */
    for (size_t y = 12; y <= 51; ++y) {
        for (size_t x = 12; x <= 51; ++x) {
            unsigned coverage = 255;
            if (x == 12 || x == 51) {
                coverage = 128;
            }
            if (y == 12 || y == 51) {
                coverage = (coverage + 1) / 2;
            }
            pixels[y * 64 + x] = (uint8_t)coverage;
        }
    }
    esp_vision_libs_line_t lines[128];
    esp_vision_libs_line_buffer_t line_results = {lines, 128, 0, 0};
    const esp_vision_libs_lines_config_t hough = {1, 1, 1000, 10, 10, 128};
    OK(esp_vision_libs_find_lines(context, &image, NULL, &hough, &line_results));
    printf("S2_HOUGH count=%zu\n", line_results.count);
    for (size_t i = 0; i < line_results.count; ++i) {
        printf("S2_LINE %d %d %d %d\n", (int)lines[i].segment.p1.x, (int)lines[i].segment.p1.y, (int)lines[i].segment.p2.x, (int)lines[i].segment.p2.y);
    }
    CHECK(line_results.count >= 4);
    bool vertical = false, horizontal = false;
    for (size_t i = 0; i < line_results.count; ++i) {
        vertical |= lines[i].segment.p1.x >= 10 && lines[i].segment.p1.x <= 14 && lines[i].segment.p2.x >= 10 && lines[i].segment.p2.x <= 14;
        horizontal |= lines[i].segment.p1.y >= 10 && lines[i].segment.p1.y <= 14 && lines[i].segment.p2.y >= 10 && lines[i].segment.p2.y <= 14;
    }
    CHECK(vertical && horizontal);
    const esp_vision_libs_line_segments_config_t segments = {0, 15, 100, 128};
    OK(esp_vision_libs_find_line_segments(context, &image, NULL, &segments, &line_results));
    CHECK(line_results.count >= 4);
    static esp_vision_libs_line_t reserved_lines[128];
    feature_storage_t storage = {.items = reserved_lines, .items_capacity = sizeof(reserved_lines)};
    const esp_vision_libs_result_allocator_t allocator = {reserve_feature, &storage};
    esp_vision_libs_line_buffer_t reserved = {0};
    OK(esp_vision_libs_find_line_segments_with_allocator(context, &image, NULL, &segments, false, &allocator, &reserved));
    CHECK(storage.calls == 1 && storage.items_bytes == line_results.count * sizeof(*lines) && !storage.payload_bytes);
    CHECK(reserved.count == line_results.count && reserved.items == reserved_lines);
    for (size_t i = 0; i < reserved.count; ++i) {
        CHECK(reserved_lines[i].segment.p1.x == lines[i].segment.p1.x &&
              reserved_lines[i].segment.p1.y == lines[i].segment.p1.y &&
              reserved_lines[i].segment.p2.x == lines[i].segment.p2.x &&
              reserved_lines[i].segment.p2.y == lines[i].segment.p2.y &&
              reserved_lines[i].theta_degrees == lines[i].theta_degrees &&
              reserved_lines[i].rho == lines[i].rho &&
              reserved_lines[i].magnitude == lines[i].magnitude);
    }
    esp_vision_libs_rectangle_t rectangles[16];
    esp_vision_libs_rectangle_buffer_t rectangle_results = {rectangles, 16, 0, 0};
    const esp_vision_libs_rectangles_config_t rectangle_config = {1000, 16};
    OK(esp_vision_libs_find_rectangles(context, &image, NULL, &rectangle_config, &rectangle_results));
    CHECK(rectangle_results.count >= 1);
    bool found_rectangle = false;
    for (size_t i = 0; i < rectangle_results.count; ++i) {
        found_rectangle |= rectangles[i].box.x >= 10 && rectangles[i].box.x <= 14 &&
                           rectangles[i].box.y >= 10 && rectangles[i].box.y <= 14 &&
                           rectangles[i].box.width >= 37 && rectangles[i].box.width <= 43 &&
                           rectangles[i].box.height >= 37 && rectangles[i].box.height <= 43;
    }
    CHECK(found_rectangle);
    memset(pixels, 0, sizeof(pixels));
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            if ((x - 32) * (x - 32) + (y - 32) * (y - 32) <= 12 * 12) {
                pixels[y * 64 + x] = 255;
            }
        }
    }
    esp_vision_libs_circle_t circles[64];
    esp_vision_libs_circle_buffer_t circle_results = {circles, 64, 0, 0};
    const esp_vision_libs_circles_config_t circle_config = {1, 1, 1000, 5, 5, 5, 10, 14, 1, 64};
    OK(esp_vision_libs_find_circles(context, &image, NULL, &circle_config, &circle_results));
    bool found_circle = false;
    for (size_t i = 0; i < circle_results.count; ++i) {
        found_circle |= circles[i].circle.x >= 30 && circles[i].circle.x <= 34 &&
                        circles[i].circle.y >= 30 && circles[i].circle.y <= 34 &&
                        circles[i].circle.radius >= 10 && circles[i].circle.radius <= 14;
    }
    CHECK(found_circle);
    /* Pupil: a dark disk on a uniform white field, center well inside ROI. */
    for (size_t i = 0; i < sizeof(pixels); ++i) {
        pixels[i] = (uint8_t)(255 - pixels[i]);
    }
    esp_vision_libs_eye_result_t eye = {0};
    const esp_vision_libs_rect_t eye_roi = {0, 0, 64, 64};
    OK(esp_vision_libs_find_eye(context, &image, &eye_roi, &eye));
    CHECK(eye.valid && eye.center.x >= 29 && eye.center.x <= 35 && eye.center.y >= 29 && eye.center.y <= 35);
    CHECK(legacy_line_detectors_match(context));
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_DETECTOR_GEOMETRY_PASS");
    return 0;
}

static void render_tag16h5(uint8_t *pixels, unsigned scale, uint16_t code, uint8_t black, uint8_t white, bool blur)
{
    enum { SIDE = 80 };
    const unsigned offset = (SIDE - 6 * scale) / 2;
    memset(pixels, white, SIDE * SIDE);
    for (unsigned y = 0; y < 6; ++y) {
        for (unsigned x = 0; x < 6; ++x) {
            const bool bit = x && y && x < 5 && y < 5 && ((code >> (15 - ((y - 1) * 4 + x - 1))) & 1U);
            for (unsigned row = 0; row < scale; ++row) {
                memset(pixels + (offset + y * scale + row) * SIDE + offset + x * scale, bit ? white : black, scale);
            }
        }
    }
    if (blur) {
        /* Integer [1 2 1] x [1 2 1] / 16 blur, independently generated
         * rather than using a Libs filter to build its own detector oracle. */
        static uint8_t source[SIDE * SIDE];
        memcpy(source, pixels, sizeof(source));
        for (unsigned y = 1; y + 1 < SIDE; ++y) {
            for (unsigned x = 1; x + 1 < SIDE; ++x) {
                unsigned sum = 0;
                for (unsigned row = 0; row < 3; ++row) {
                    for (unsigned col = 0; col < 3; ++col) {
                        sum += source[(y + row - 1) * SIDE + x + col - 1] * (row == 1 ? 2U : 1U) * (col == 1 ? 2U : 1U);
                    }
                }
                pixels[y * SIDE + x] = (uint8_t)((sum + 8) / 16);
            }
        }
    }
}

int vision_libs_s2_apriltag_contract(void)
{
    enum { SIDE = 80, SCALE = 8 };
    static uint8_t pixels[SIDE * SIDE];
    memset(pixels, 255, sizeof(pixels));
    /* Tag16h5 ID 0 codeword 0x231b, 4x4 payload, one-cell black border,
     * surrounded by two white quiet cells. Bit order is top-left MSB. */
    for (unsigned y = 0; y < 6; ++y) {
        for (unsigned x = 0; x < 6; ++x) {
            const bool white = x && y && x < 5 && y < 5 && ((0x231bU >> (15 - ((y - 1) * 4 + x - 1))) & 1U);
            for (unsigned row = 0; row < SCALE; ++row) {
                memset(pixels + ((y + 2) * SCALE + row) * SIDE + (x + 2) * SCALE, white ? 255 : 0, SCALE);
            }
        }
    }
    esp_vision_libs_context_config_t limits = {0};
    limits.workspace_internal_bytes = 65536;
    limits.workspace_psram_bytes = 1024 * 1024;
    limits.persistent_internal_limit = 262144;
    limits.total_peak_internal_limit = 524288;
    limits.persistent_psram_limit = 2 * 1024 * 1024;
    limits.total_peak_psram_limit = 4 * 1024 * 1024;
    esp_vision_libs_context_t context = NULL;
    s2_image_fixture_memory(&limits);
    /* Quad thresholding/union-find explicitly request INTERNAL scratch.
     * Preserve the proven 64 KiB reservation for these positive fixtures. */
    limits.workspace_internal_bytes = 65536;
    OK(esp_vision_libs_context_create(&limits, &context));
    const esp_vision_libs_image_view_t image = {pixels, sizeof(pixels), SIDE, SIDE, SIDE, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_apriltag_t tags[4];
    esp_vision_libs_apriltag_buffer_t results = {tags, 4, 0, 0};
    const esp_vision_libs_apriltags_config_t config = {ESP_VISION_LIBS_TAG16H5, false, 0, 0, 0, 0, 4};
    esp_vision_libs_memory_info_t before = {0}, after = {0};
    OK(esp_vision_libs_context_get_memory_info(context, &before));
    OK(esp_vision_libs_find_apriltags(context, &image, NULL, &config, &results));
    CHECK(results.count == 1 && results.required_count == 1);
    CHECK(tags[0].id == 0 && tags[0].family == ESP_VISION_LIBS_TAG16H5 && tags[0].hamming == 0 && !tags[0].pose_valid);
    CHECK(tags[0].centroid_x >= 38 && tags[0].centroid_x <= 42 && tags[0].centroid_y >= 38 && tags[0].centroid_y <= 42);
    feature_storage_t storage = {.items = tags, .items_capacity = sizeof(tags)};
    const esp_vision_libs_result_allocator_t allocator = {reserve_feature, &storage};
    esp_vision_libs_apriltag_buffer_t allocated = {0};
    OK(esp_vision_libs_find_apriltags_with_allocator(context, &image, NULL, &config, &allocator, &allocated));
    CHECK(storage.calls == 1 && allocated.items == tags && allocated.count == 1 &&
          tags[0].id == 0 && !tags[0].pose_valid);
    results.items = NULL; results.capacity = 0;
    CHECK(esp_vision_libs_find_apriltags(context, &image, NULL, &config, &results) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(results.count == 0 && results.required_count == 1);
    results.items = tags; results.capacity = 4;
    for (unsigned scale = 6; scale <= 10; ++scale) {
        for (unsigned variant = 0; variant < 3; ++variant) {
            printf("S2_APRILTAG_VARIANT scale=%u variant=%u\n", scale, variant);
            render_tag16h5(pixels, scale, 0x231b, variant == 1 ? 64 : 0, variant == 1 ? 192 : 255, variant == 2);
            OK(esp_vision_libs_find_apriltags(context, &image, NULL, &config, &results));
            CHECK(results.count == 1 && results.required_count == 1);
            CHECK(tags[0].id == 0 && tags[0].family == ESP_VISION_LIBS_TAG16H5 && tags[0].hamming == 0 && !tags[0].pose_valid);
            CHECK(tags[0].centroid_x >= 38 && tags[0].centroid_x <= 42 && tags[0].centroid_y >= 38 && tags[0].centroid_y <= 42);
            OK(esp_vision_libs_context_get_memory_info(context, &after));
            CHECK(after.owned_internal_current == before.owned_internal_current);
            CHECK(after.owned_psram_current == before.owned_psram_current);
        }
    }
    for (unsigned negative = 0; negative < 3; ++negative) {
        printf("S2_APRILTAG_NEGATIVE variant=%u\n", negative);
        if (negative < 2) {
            memset(pixels, negative ? 128 : 255, sizeof(pixels));
        } else {
            /* All-zero payload is at least four bits from every tag16h5
             * codeword (rotation cannot change its Hamming distance). */
            render_tag16h5(pixels, SCALE, 0, 0, 255, false);
        }
        OK(esp_vision_libs_find_apriltags(context, &image, NULL, &config, &results));
        CHECK(results.count == 0 && results.required_count == 0);
        OK(esp_vision_libs_context_get_memory_info(context, &after));
        CHECK(after.owned_internal_current == before.owned_internal_current);
        CHECK(after.owned_psram_current == before.owned_psram_current);
    }
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_APRILTAG_PASS");
    return 0;
}
