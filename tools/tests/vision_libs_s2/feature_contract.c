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
#include "esp_vision_libs/image/codec.h"
#include "evl_imlib_platform.h"
#include "evl_imlib_scope.h"
#include "evl_imlib_symbols.h"
#include "image_features_backend.h"
// The native decoder uses upstream enums that exceed the C11 int range.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include "imlib.h"
#pragma GCC diagnostic pop
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("S2_FEATURE_FAIL %s:%d %s\n", __FILE__, __LINE__, #condition); \
        return 1; \
    } \
} while (0)
#define OK(expression) do { esp_vision_libs_status_t check_status = (expression); if (check_status != ESP_VISION_LIBS_OK) { printf("S2_STATUS %s:%d status=%d\n", __FILE__, __LINE__, (int)check_status); } CHECK(check_status == ESP_VISION_LIBS_OK); } while (0)

typedef struct {
    esp_vision_libs_context_t context;
    unsigned calls;
    bool fail;
    bool reentry_busy;
    const esp_vision_libs_image_view_t *nested_image;
    esp_vision_libs_status_t nested_status;
} callback_state_t;

static esp_vision_libs_status_t blob_callback(void *user, const esp_vision_libs_blob_view_t *blob, bool *accept)
{
    callback_state_t *state = user;
    ++state->calls;
    esp_vision_libs_memory_info_t memory = {0};
    state->reentry_busy = esp_vision_libs_context_get_memory_info(state->context, &memory) == ESP_VISION_LIBS_BUSY;
    if (!blob || !blob->blob || !accept) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (state->nested_image) {
        const esp_vision_libs_histogram_config_t config = {.bin_count = {256, 0, 0}};
        esp_vision_libs_statistics_t stats;
        state->nested_status = esp_vision_libs_image_statistics(NULL, state->nested_image, NULL, &config, &stats);
    }
    *accept = true;
    return state->fail ? ESP_VISION_LIBS_BACKEND_ERROR : ESP_VISION_LIBS_OK;
}

static esp_vision_libs_status_t blob_result(void *user, const esp_vision_libs_blob_view_t *view)
{
    unsigned *count = user;
    ++*count;
    return view->blob->pixels == 6 && view->histogram_count && view->histogram_bins ?
           ESP_VISION_LIBS_OK : ESP_VISION_LIBS_BACKEND_ERROR;
}

static int diamond_template_borrow_contract(esp_vision_libs_context_t reference)
{
    enum { WIDTH = 40, HEIGHT = 24, PATCH_WIDTH = 7, PATCH_HEIGHT = 5, X = 17, Y = 10 };
    uint8_t scene[WIDTH * HEIGHT] = {0}, saved_scene[sizeof(scene)];
    uint8_t padded[HEIGHT][WIDTH + 3] = {{0}};
    uint8_t pattern[PATCH_WIDTH * PATCH_HEIGHT], saved_pattern[sizeof(pattern)];
    for (size_t i = 0; i < sizeof(pattern); ++i) {
        pattern[i] = (uint8_t)(((i + 7) * 47) ^ (i * 19));
    }
    for (unsigned y = 0; y < PATCH_HEIGHT; ++y) {
        memcpy(scene + (y + Y) * WIDTH + X, pattern + y * PATCH_WIDTH, PATCH_WIDTH);
    }
    for (unsigned y = 0; y < HEIGHT; ++y) {
        memcpy(padded[y], scene + y * WIDTH, WIDTH);
        memset(padded[y] + WIDTH, 0x5a, 3);
    }
    memcpy(saved_scene, scene, sizeof(scene));
    memcpy(saved_pattern, pattern, sizeof(pattern));
    const esp_vision_libs_image_view_t image = {scene, sizeof(scene), WIDTH, HEIGHT, WIDTH, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t staged = {padded, sizeof(padded), WIDTH, HEIGHT, WIDTH + 3, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t needle = {
        pattern, sizeof(pattern), PATCH_WIDTH, PATCH_HEIGHT, PATCH_WIDTH, ESP_VISION_LIBS_GRAY8
    };
    // DS historically searches the full scene with its own candidate step sequence.
    const esp_vision_libs_rect_t roi = {0, 0, 12, 12};
    const esp_vision_libs_template_config_t config = {ESP_VISION_LIBS_SEARCH_DS, 0.99f, 11};
    esp_vision_libs_template_result_t expected = {0};
    OK(evl_imlib_feature_run(reference, FEATURE_TEMPLATE, &staged, &roi, &config, sizeof(config), &expected, &needle, NULL));
    CHECK(expected.valid && expected.box.x == X && expected.box.y == Y &&
          expected.box.width == PATCH_WIDTH && expected.box.height == PATCH_HEIGHT);
    CHECK(fabsf(expected.correlation - 1.0f) < 0.00001f);

    size_t workspace;
    CHECK(evl_native_scratch_bound(sizeof(scene) * sizeof(uint32_t), &workspace));
    const esp_vision_libs_context_config_t limits = {
        .workspace_internal_bytes = workspace, .persistent_internal_limit = 8192, .total_peak_internal_limit = 16384,
    };
    esp_vision_libs_context_t direct = NULL;
    OK(esp_vision_libs_context_create(&limits, &direct));
    esp_vision_libs_template_result_t actual = expected;
    CHECK(evl_imlib_feature_run(direct, FEATURE_TEMPLATE, &staged, &roi, &config, sizeof(config),
                                &actual, &needle, NULL) == ESP_VISION_LIBS_NO_MEMORY);
    CHECK(actual.valid == expected.valid && actual.box.x == expected.box.x && actual.box.y == expected.box.y &&
          actual.correlation == expected.correlation);
    OK(evl_imlib_feature_run(direct, FEATURE_TEMPLATE, &image, &roi, &config, sizeof(config), &actual, &needle, NULL));
    CHECK(actual.valid == expected.valid && actual.box.x == expected.box.x && actual.box.y == expected.box.y &&
          actual.box.width == expected.box.width && actual.box.height == expected.box.height &&
          actual.correlation == expected.correlation);
    CHECK(memcmp(scene, saved_scene, sizeof(scene)) == 0 && memcmp(pattern, saved_pattern, sizeof(pattern)) == 0);
    OK(esp_vision_libs_context_destroy(&direct));
    return 0;
}

static int diamond_template_direct_contract(esp_vision_libs_context_t reference)
{
    const esp_vision_libs_context_config_t limits = {
        .persistent_internal_limit = 4096, .total_peak_internal_limit = 4096,
    };
    esp_vision_libs_context_t direct = NULL;
    OK(esp_vision_libs_context_create(&limits, &direct));
    enum { WIDTH = 19, HEIGHT = 15, SCENE_STRIDE = WIDTH + 3, PATTERN_STRIDE = WIDTH + 2 };
    uint8_t scene[HEIGHT * SCENE_STRIDE], pattern[HEIGHT * PATTERN_STRIDE];
    const esp_vision_libs_image_view_t image = {scene, sizeof(scene), WIDTH, HEIGHT, SCENE_STRIDE, ESP_VISION_LIBS_GRAY8};
    const unsigned widths[] = {1, 4, 5, 13, WIDTH};
    const unsigned heights[] = {1, 3, 4, 12, HEIGHT};
    uint32_t random = UINT32_C(0xada571b8);
    for (unsigned sequence = 0; sequence < 8; ++sequence) {
        for (size_t i = 0; i < sizeof(scene); ++i) {
            random = random * UINT32_C(1664525) + UINT32_C(1013904223);
            scene[i] = sequence == 2 ? 13 : random >> 24;
        }
        for (size_t i = 0; i < sizeof(pattern); ++i) {
            random = random * UINT32_C(1664525) + UINT32_C(1013904223);
            pattern[i] = sequence == 1 ? 25 : random >> 24;
        }
        for (size_t w = 0; w < sizeof(widths) / sizeof(*widths); ++w) {
            for (size_t h = 0; h < sizeof(heights) / sizeof(*heights); ++h) {
                if (sequence == 7) {
                    /* Pin a match at the initial center while both half steps
                     * reuse the same diagonal candidates. */
                    const size_t x = WIDTH / 2 - widths[w] / 2, y = HEIGHT / 2 - heights[h] / 2;
                    for (size_t row = 0; row < heights[h]; ++row) {
                        memcpy(pattern + row * PATTERN_STRIDE, scene + (y + row) * SCENE_STRIDE + x, widths[w]);
                    }
                }
                const esp_vision_libs_image_view_t needle = {
                    pattern, sizeof(pattern), widths[w], heights[h], PATTERN_STRIDE, ESP_VISION_LIBS_GRAY8
                };
                const esp_vision_libs_rect_t area = {WIDTH - widths[w], HEIGHT - heights[h], widths[w], heights[h]};
                const esp_vision_libs_rect_t *roi = sequence % 2 ? &area : NULL;
                const esp_vision_libs_template_config_t config = {
                    ESP_VISION_LIBS_SEARCH_DS, sequence % 2 ? 0.4f : -1.0f, sequence + 1
                };
                size_t workspace = SIZE_MAX;
                OK(esp_vision_libs_match_template_workspace(&image, &needle, roi, &config, &workspace));
                CHECK(workspace == 0);
                esp_vision_libs_template_result_t expected = {0}, actual = {0};
                OK(evl_imlib_feature_run(reference, FEATURE_TEMPLATE, &image, roi, &config, sizeof(config),
                                         &expected, &needle, NULL));
                OK(esp_vision_libs_match_template(direct, &image, &needle, roi, &config, &actual));
                CHECK(memcmp(&actual.correlation, &expected.correlation, sizeof(actual.correlation)) == 0);
                CHECK(actual.valid == expected.valid &&
                      actual.box.x == expected.box.x && actual.box.y == expected.box.y &&
                      actual.box.width == expected.box.width && actual.box.height == expected.box.height);
            }
        }
    }
    esp_vision_libs_memory_info_t memory;
    OK(esp_vision_libs_context_get_memory_info(direct, &memory));
    CHECK(!memory.workspace_internal_reserved && !memory.workspace_psram_reserved &&
          !memory.workspace_internal_high_water && !memory.workspace_psram_high_water);
    OK(esp_vision_libs_context_destroy(&direct));
    return 0;
}

int vision_libs_s2_features_contract(void)
{
    esp_vision_libs_context_config_t context_config = {0};
    context_config.workspace_internal_bytes = 65536;
    context_config.persistent_internal_limit = 131072;
    context_config.total_peak_internal_limit = 262144;
    esp_vision_libs_context_t context = NULL;
    s2_image_fixture_memory(&context_config);
    OK(esp_vision_libs_context_create(&context_config, &context));
    CHECK(diamond_template_borrow_contract(context) == 0);
    CHECK(diamond_template_direct_contract(context) == 0);
    _Alignas(esp_vision_libs_blob_t) _Alignas(uint32_t) uint8_t pixels[sizeof(esp_vision_libs_blob_t) + 64] = {0};
    for (size_t y = 2; y < 4; ++y) {
        for (size_t x = 1; x < 4; ++x) {
            pixels[y * 8 + x] = 255;
        }
    }
    const esp_vision_libs_image_view_t image = {pixels, sizeof(pixels), 8, 8, 8, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_threshold_t threshold = {{200, 0, 0}, {255, 0, 0}};
    esp_vision_libs_blobs_config_t config = {0};
    config.thresholds = (esp_vision_libs_thresholds_t) {
        &threshold, 1, false
    };
    config.x_stride = config.y_stride = 1;
    config.x_hist_bins_max = config.y_hist_bins_max = 8;
    config.max_results = 4;
    esp_vision_libs_blob_t items[4];
    uint32_t bins[64];
    esp_vision_libs_blob_buffer_t result = {items, 4, 0, 0};
    esp_vision_libs_u32_buffer_t histograms = {bins, 64, 0, 0};
    uint8_t saved_pixels[sizeof(pixels)];
    memcpy(saved_pixels, pixels, sizeof(pixels));
    memset(items, 0x5a, sizeof(items));
    memset(bins, 0x7b, sizeof(bins));
    uint8_t saved_items[sizeof(items)], saved_bins[sizeof(bins)];
    memcpy(saved_items, items, sizeof(items));
    memcpy(saved_bins, bins, sizeof(bins));
    result.count = 2;
    result.required_count = 3;
    histograms.count = 17;
    histograms.required_count = 19;

    CHECK(evl_imlib_try_lock());
    const esp_vision_libs_status_t busy = esp_vision_libs_find_blobs(context, &image, NULL, &config, NULL, &result, &histograms);
    const bool busy_preserved = result.count == 2 && result.required_count == 3 && histograms.count == 17 && histograms.required_count == 19;
    result.items = (esp_vision_libs_blob_t *)pixels;
    result.capacity = 1;
    const esp_vision_libs_status_t items_alias = esp_vision_libs_find_blobs(context, &image, NULL, &config, NULL, &result, &histograms);
    evl_imlib_unlock();
    CHECK(items_alias == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(result.count == 2 && result.required_count == 3 && histograms.count == 17 && histograms.required_count == 19);
    CHECK(busy == ESP_VISION_LIBS_BUSY && busy_preserved);
    result.items = items;
    result.capacity = 4;
    histograms.items = (uint32_t *)pixels;
    histograms.capacity = 20;
    CHECK(esp_vision_libs_find_blobs(context, &image, NULL, &config, NULL, &result, &histograms) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    histograms.items = bins;
    histograms.capacity = 64;
    const esp_vision_libs_image_view_t unsupported = {pixels, sizeof(pixels), 2, 8, 8, ESP_VISION_LIBS_RGB888};
    CHECK(esp_vision_libs_find_blobs(context, &unsupported, NULL, &config, NULL, &result, &histograms) == ESP_VISION_LIBS_UNSUPPORTED);
    const esp_vision_libs_threshold_t invalid_threshold = {{200, 0, 0}, {256, 0, 0}};
    esp_vision_libs_blobs_config_t invalid_config = config;
    invalid_config.thresholds.items = &invalid_threshold;
    CHECK(esp_vision_libs_find_blobs(context, &image, NULL, &invalid_config, NULL, &result, &histograms) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(result.count == 2 && result.required_count == 3 && histograms.count == 17 && histograms.required_count == 19);
    CHECK(memcmp(pixels, saved_pixels, sizeof(pixels)) == 0);
    CHECK(memcmp(items, saved_items, sizeof(items)) == 0 && memcmp(bins, saved_bins, sizeof(bins)) == 0);
    OK(esp_vision_libs_find_blobs(context, &image, NULL, &config, NULL, &result, &histograms));
    CHECK(result.count == 1 && result.required_count == 1);
    CHECK(items[0].box.x == 1 && items[0].box.y == 2 && items[0].box.width == 3 && items[0].box.height == 2);
    CHECK(items[0].pixels == 6 && items[0].threshold_code == 1 && items[0].merged_count == 1);
    CHECK(fabsf(items[0].centroid_x - 2.0f) < 0.00001f && fabsf(items[0].centroid_y - 2.5f) < 0.00001f);
    CHECK(fabsf(items[0].density - 1.0f) < 0.00001f);
    const esp_vision_libs_range_t ranges[] = {items[0].x_histogram, items[0].y_histogram};
    for (size_t axis = 0; axis < 2; ++axis) {
        CHECK(ranges[axis].count > 0 && ranges[axis].offset <= histograms.count);
        CHECK(ranges[axis].count <= histograms.count - ranges[axis].offset);
        uint32_t sum = 0;
        for (size_t i = 0; i < ranges[axis].count; ++i) {
            sum += bins[ranges[axis].offset + i];
        }
        CHECK(sum == 6);
    }
    result.capacity = 0;
    result.items = NULL;
    CHECK(esp_vision_libs_find_blobs(context, &image, NULL, &config, NULL, &result, &histograms) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(result.count == 0 && result.required_count == 1);
    callback_state_t state = {.context = context};
    const esp_vision_libs_blob_callbacks_t callbacks = {blob_callback, NULL, &state};
    CHECK(esp_vision_libs_find_blobs(context, &image, NULL, &config, &callbacks, &result, &histograms) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(state.calls == 0 && result.count == 0 && result.required_count == 0);
    result.items = items;
    result.capacity = 4;
    state.fail = true;
    CHECK(esp_vision_libs_find_blobs(context, &image, NULL, &config, &callbacks, &result, &histograms) == ESP_VISION_LIBS_CALLBACK_ERROR);
    CHECK(state.calls == 1 && state.reentry_busy && result.count == 0);
    state.fail = false;
    state.calls = 0;
    OK(esp_vision_libs_find_blobs(context, &image, NULL, &config, &callbacks, &result, &histograms));
    CHECK(state.calls == 1 && state.reentry_busy && result.count == 1);
    unsigned delivered = 0;
    state.calls = 0;
    state.nested_image = &image;
    state.nested_status = ESP_VISION_LIBS_BUSY;
    OK(esp_vision_libs_find_blobs_each(NULL, &image, NULL, &config, &callbacks, blob_result, &delivered));
    CHECK(state.calls == 1 && delivered == 1 && state.nested_status == ESP_VISION_LIBS_OK);
    state.fail = true;
    CHECK(esp_vision_libs_find_blobs_each(NULL, &image, NULL, &config, &callbacks, blob_result, &delivered) ==
          ESP_VISION_LIBS_CALLBACK_ERROR);
    CHECK(state.calls == 2 && delivered == 1);
    uint8_t *vga_pixels = calloc(640 * 480, 1);
    CHECK(vga_pixels);
    const esp_vision_libs_image_view_t vga = {vga_pixels, 640 * 480, 640, 480, 640, ESP_VISION_LIBS_GRAY8};
    OK(esp_vision_libs_find_blobs_each(NULL, &vga, NULL, &config, &callbacks, blob_result, &delivered));
    CHECK(state.calls == 2 && delivered == 1);
    free(vga_pixels);

    esp_vision_libs_threshold_t threshold_items[33] = {0};
    for (size_t i = 0; i < 31; ++i) {
        threshold_items[i] = (esp_vision_libs_threshold_t) {
            {1, 0, 0}, {0, 0, 0}
        };
    }
    threshold_items[31] = threshold;
    config.thresholds = (esp_vision_libs_thresholds_t) {
        threshold_items, 32, false
    };
    OK(esp_vision_libs_find_blobs(context, &image, NULL, &config, NULL, &result, &histograms));
    CHECK(result.count == 1 && items[0].pixels == 6 &&
          items[0].threshold_code == UINT32_C(0x80000000));

    config.thresholds.count = 33;
    CHECK(esp_vision_libs_find_blobs(context, &image, NULL, &config, NULL, &result, &histograms) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(result.count == 1 && items[0].threshold_code == UINT32_C(0x80000000));

    config.thresholds.count = 0;
    config.thresholds.items = NULL;
    OK(esp_vision_libs_find_blobs(context, &image, NULL, &config, NULL, &result, &histograms));
    CHECK(result.count == 0);

    /* A nonconstant unique template has exact normalized correlation one. */
    uint8_t scene[100] = {0};
    const uint8_t patch[18] = {3, 190, 27, 37, 100, 0, 81, 5, 149, 88, 33, 0, 255, 63, 91, 220, 8, 0};
    for (size_t row = 0; row < 3; ++row) {
        memcpy(scene + (row + 4) * 10 + 2, patch + row * 6, 5);
    }
    const esp_vision_libs_image_view_t scene_view = {scene, 100, 10, 10, 10, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t patch_view = {patch, sizeof(patch), 5, 3, 6, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_template_config_t match = {ESP_VISION_LIBS_SEARCH_EX, 0.99f, 1};
    /* Admission failures must preserve both array counts and fixed results. */
    esp_vision_libs_line_buffer_t lines = {NULL, 0, 7, 9};
    const esp_vision_libs_lines_config_t line_config = {1, 1, 0, 0, 0, 1};
    esp_vision_libs_template_result_t sentinel = {true, {1, 2, 3, 4}, 0.5f};
    esp_vision_libs_statistics_t stats = {.channels = ESP_VISION_LIBS_CHANNEL_GRAY};
    stats.values[0].mean = 1234;
    unsigned char template_before[sizeof(sentinel)], stats_before[sizeof(stats)];
    memcpy(template_before, &sentinel, sizeof(sentinel));
    memcpy(stats_before, &stats, sizeof(stats));
    const esp_vision_libs_histogram_config_t histogram_config = {{NULL, 0, false}, {256, 0, 0}, NULL};
    OK(evl_context_enter(context));
    const esp_vision_libs_status_t line_busy = esp_vision_libs_find_lines(context, &scene_view, NULL, &line_config, &lines);
    const esp_vision_libs_status_t template_busy = esp_vision_libs_match_template(context, &scene_view, &patch_view, NULL, &match, &sentinel);
    const esp_vision_libs_status_t stats_busy = esp_vision_libs_image_statistics(context, &scene_view, NULL, &histogram_config, &stats);
    evl_context_leave(context);
    CHECK(line_busy == ESP_VISION_LIBS_BUSY && lines.count == 7 && lines.required_count == 9);
    CHECK(template_busy == ESP_VISION_LIBS_BUSY && memcmp(template_before, &sentinel, sizeof(sentinel)) == 0);
    CHECK(stats_busy == ESP_VISION_LIBS_BUSY && memcmp(stats_before, &stats, sizeof(stats)) == 0);
    uint8_t rgb_scene[300] = {0};
    const esp_vision_libs_image_view_t unsupported_view = {rgb_scene, sizeof(rgb_scene), 10, 10, 30, ESP_VISION_LIBS_RGB888};
    CHECK(esp_vision_libs_find_lines(context, &unsupported_view, NULL, &line_config, &lines) == ESP_VISION_LIBS_UNSUPPORTED);
    CHECK(lines.count == 7 && lines.required_count == 9);
    CHECK(esp_vision_libs_match_template(context, &unsupported_view, &patch_view, NULL, &match, &sentinel) == ESP_VISION_LIBS_UNSUPPORTED);
    CHECK(memcmp(template_before, &sentinel, sizeof(sentinel)) == 0);
    CHECK(esp_vision_libs_image_statistics(context, &unsupported_view, NULL, &histogram_config, &stats) == ESP_VISION_LIBS_UNSUPPORTED);
    CHECK(memcmp(stats_before, &stats, sizeof(stats)) == 0);
    esp_vision_libs_template_result_t location = {0};
    OK(esp_vision_libs_match_template(context, &scene_view, &patch_view, NULL, &match, &location));
    CHECK(location.valid && location.box.x == 2 && location.box.y == 4 && location.box.width == 5 && location.box.height == 3);
    CHECK(fabsf(location.correlation - 1.0f) < 0.00001f);
    const esp_vision_libs_template_config_t step_two = {ESP_VISION_LIBS_SEARCH_EX, 0.99f, 2};
    const esp_vision_libs_rect_t template_roi = {0, 2, 8, 8};
    size_t workspace;
    OK(esp_vision_libs_match_template_workspace(&scene_view, &patch_view, &template_roi, &step_two, &workspace));
    CHECK(workspace >= 64 && workspace < 72);
    const esp_vision_libs_context_config_t small = {
        .workspace_internal_bytes = workspace, .persistent_internal_limit = 4096,
        .total_peak_internal_limit = 4096,
    };
    esp_vision_libs_context_t rolling = NULL;
    OK(esp_vision_libs_context_create(&small, &rolling));
    OK(esp_vision_libs_match_template(rolling, &scene_view, &patch_view, &template_roi, &step_two, &location));
    CHECK(location.valid && location.box.x == 2 && location.box.y == 4 && fabsf(location.correlation - 1.0f) < 0.00001f);
    OK(esp_vision_libs_context_destroy(&rolling));
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_FEATURES_PASS");
    return 0;
}

static bool probe_failure_unchanged(const uint8_t *input, size_t size, esp_vision_libs_status_t expected)
{
    esp_vision_libs_encoded_info_t info;
    unsigned char before[sizeof(info)];
    memset(&info, 0xa5, sizeof(info));
    memcpy(before, &info, sizeof(info));
    return esp_vision_libs_image_probe((esp_vision_libs_bytes_view_t) {
        input, size
    }, &info) == expected &&
    !memcmp(&info, before, sizeof(info));
}

typedef struct {
    void *data;
    size_t exact_capacity;
    unsigned exact_at;
    unsigned calls;
    unsigned fail_at;
} jpeg_store_t;

static esp_vision_libs_status_t jpeg_reserve(void *user, size_t minimum, void **data, size_t *capacity)
{
    jpeg_store_t *store = user;
    if (++store->calls == store->fail_at) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    size_t granted = store->calls == store->exact_at ? store->exact_capacity : minimum;
    if (granted < minimum) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    void *storage = realloc(store->data, granted);
    if (!storage) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    store->data = *data = storage;
    *capacity = granted;
    return ESP_VISION_LIBS_OK;
}

static int jpeg_borrowed_rows(void)
{
    enum { WIDTH = 35, HEIGHT = 19, STRIDE = 80, STORAGE = STRIDE * HEIGHT + 4 };
    _Alignas(4) uint8_t source[STORAGE], before[STORAGE], packed[2 * WIDTH * HEIGHT];
    uint8_t reference[4096], actual[4096];
    const esp_vision_libs_transform_config_t identity = {
        .x_scale = 1, .y_scale = 1, .black_background = true, .alpha = 255, .rgb_channel = -1,
    };
    const esp_vision_libs_rect_t crop = {3, 2, 29, 15};
    const esp_vision_libs_context_config_t no_workspace = {
        .persistent_internal_limit = 65536, .total_peak_internal_limit = 65536,
    };
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&no_workspace, &context));
    for (unsigned format = ESP_VISION_LIBS_GRAY8; format <= ESP_VISION_LIBS_RGB565_LE; ++format) {
        const size_t step = format == ESP_VISION_LIBS_GRAY8 ? 1 : 2;
        const size_t stride = format == ESP_VISION_LIBS_GRAY8 ? STRIDE - 1 : STRIDE;
        const size_t capacity = stride * (HEIGHT - 1) + WIDTH * step;
        esp_vision_libs_image_view_t image = {source + step, capacity, WIDTH, HEIGHT, stride, format};
        memset(source, 0xa6, sizeof(source));
        for (unsigned y = 0; y < HEIGHT; ++y) {
            for (unsigned x = 0; x < WIDTH * step; ++x) {
                source[step + y * stride + x] = (x * 37u + y * 17u) ^ (x >> 2);
            }
        }
        memcpy(before, source, sizeof(source));
        for (unsigned region = 0; region < 2; ++region) {
            const unsigned width = region ? crop.width : WIDTH;
            const unsigned height = region ? crop.height : HEIGHT;
            for (unsigned y = 0; y < height; ++y) {
                const size_t at = step + (y + (region ? crop.y : 0)) * stride + (region ? crop.x : 0) * step;
                memcpy(packed + y * width * step, source + at, width * step);
            }
            const esp_vision_libs_image_view_t contiguous = {
                packed, width * height * step, width, height, width * step, format
            };
            for (unsigned sampling = ESP_VISION_LIBS_JPEG_AUTO; sampling <= ESP_VISION_LIBS_JPEG_420; ++sampling) {
                const esp_vision_libs_encode_config_t codec = {ESP_VISION_LIBS_CODEC_JPEG, 55, sampling};
                esp_vision_libs_bytes_buffer_t expected = {reference, sizeof(reference), 0, 0};
                OK(esp_vision_libs_jpeg_encode_into(&contiguous, codec.quality, codec.subsampling, &expected));
                jpeg_store_t store = {0};
                esp_vision_libs_bytes_buffer_t grown = {0};
                OK(esp_vision_libs_jpeg_encode_growing(&image, region ? &crop : NULL, region ? &identity : NULL,
                                                       &codec, jpeg_reserve, &store, &grown));
                CHECK(grown.size_bytes == expected.size_bytes && !memcmp(grown.data, reference, grown.size_bytes));
                free(store.data);

                if (!region) {
                    esp_vision_libs_bytes_buffer_t output = {actual, sizeof(actual), 0, 0};
                    OK(esp_vision_libs_image_encode(context, &image, &codec, &output));
                    CHECK(output.size_bytes == expected.size_bytes && !memcmp(actual, reference, output.size_bytes));
                    memset(actual, 0xa5, sizeof(actual));
                    output.capacity_bytes = expected.size_bytes - 1;
                    CHECK(esp_vision_libs_image_encode(context, &image, &codec, &output) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
                    CHECK(output.size_bytes == 0 && output.required_bytes == expected.size_bytes);
                    for (size_t i = 0; i < sizeof(actual); ++i) {
                        CHECK(actual[i] == 0xa5);
                    }
                }
            }
        }
        CHECK(!memcmp(source, before, sizeof(source)));
    }
    OK(esp_vision_libs_context_destroy(&context));
    return 0;
}

static int compact_grayscale_jpeg(void)
{
    // Same 8x8 constant-gray baseline image as python_s3_jpeg_snapshot.
    // Single-symbol DC and AC tables make the complete JPEG just 159 bytes.
    static const uint8_t jpeg[] = {
        0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01,
        0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x06, 0x04, 0x05, 0x06, 0x05, 0x04, 0x06,
        0x06, 0x05, 0x06, 0x07, 0x07, 0x06, 0x08, 0x0a, 0x10, 0x0a, 0x0a, 0x09, 0x09, 0x0a, 0x14, 0x0e,
        0x0f, 0x0c, 0x10, 0x17, 0x14, 0x18, 0x18, 0x17, 0x14, 0x16, 0x16, 0x1a, 0x1d, 0x25, 0x1f, 0x1a,
        0x1b, 0x23, 0x1c, 0x16, 0x16, 0x20, 0x2c, 0x20, 0x23, 0x26, 0x27, 0x29, 0x2a, 0x29, 0x19, 0x1f,
        0x2d, 0x30, 0x2d, 0x28, 0x30, 0x25, 0x28, 0x29, 0x28, 0xff, 0xc0, 0x00, 0x0b, 0x08, 0x00, 0x08,
        0x00, 0x08, 0x01, 0x01, 0x11, 0x00, 0xff, 0xc4, 0x00, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xc4, 0x00, 0x14,
        0x10, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0xff, 0xda, 0x00, 0x08, 0x01, 0x01, 0x00, 0x00, 0x3f, 0x00, 0x3f, 0xff, 0xd9,
    };
    const esp_vision_libs_transform_config_t identity = {
        .x_scale = 1, .y_scale = 1, .black_background = true, .alpha = 255, .rgb_channel = -1,
    };
    uint8_t pixels[128];
    for (size_t bpp = 1; bpp <= 2; ++bpp) {
        esp_vision_libs_image_buffer_t output = {
            pixels, 64 * bpp, 8, 8, 8 * bpp, bpp == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE
        };
        esp_vision_libs_bytes_view_t input = {jpeg, sizeof(jpeg)};
        OK(esp_vision_libs_image_transform_encoded(input, output.format, NULL, &identity, &output));
        for (size_t i = 0; i < 64; ++i) {
            if (bpp == 1) {
                CHECK(pixels[i] == 128);
            } else {
                CHECK(pixels[2 * i] == 0x10 && pixels[2 * i + 1] == 0x84);
            }
        }
        memset(pixels, 0x5a, sizeof(pixels));
        input.size_bytes -= 2;
        CHECK(esp_vision_libs_image_transform_encoded(input, output.format, NULL, &identity, &output) != ESP_VISION_LIBS_OK);
        for (size_t i = 0; i < sizeof(pixels); ++i) {
            CHECK(pixels[i] == 0x5a);
        }
    }
    return 0;
}

int vision_libs_s2_codec_contract(void)
{
    CHECK(compact_grayscale_jpeg() == 0);
    CHECK(jpeg_borrowed_rows() == 0);
    const uint8_t bmp_short[] = {'B', 'M'};
    const uint8_t unknown[] = {0xff};
    const uint8_t pnm_truncated[] = "P5 1 1 255";
    const uint8_t pnm_unsupported[] = "P5 0 1 1 ";
    const uint8_t pnm_zero[] = "P5 0 1 255 ";
    const uint8_t pnm_extended_space[] = {'P', '5', 0xa0, '1', ' ', '1', ' ', '2', '5', '5', ' '};
    const uint8_t png_short[] = {137, 'P', 'N', 'G', 13, 10, 26, 10};
    CHECK(probe_failure_unchanged(bmp_short, sizeof(bmp_short), ESP_VISION_LIBS_BACKEND_ERROR));
    CHECK(probe_failure_unchanged(unknown, sizeof(unknown), ESP_VISION_LIBS_UNSUPPORTED));
    CHECK(probe_failure_unchanged(pnm_truncated, sizeof(pnm_truncated) - 1, ESP_VISION_LIBS_BACKEND_ERROR));
    CHECK(probe_failure_unchanged(pnm_unsupported, sizeof(pnm_unsupported) - 1, ESP_VISION_LIBS_UNSUPPORTED));
    CHECK(probe_failure_unchanged(pnm_zero, sizeof(pnm_zero) - 1, ESP_VISION_LIBS_INVALID_ARGUMENT));
    CHECK(probe_failure_unchanged(pnm_extended_space, sizeof(pnm_extended_space), ESP_VISION_LIBS_BACKEND_ERROR));
    CHECK(probe_failure_unchanged(png_short, sizeof(png_short), ESP_VISION_LIBS_BACKEND_ERROR));
    uint8_t bmp[58] = {0};
    bmp[0] = 'B'; bmp[1] = 'M'; bmp[2] = 54; bmp[10] = 54; bmp[14] = 40;
    bmp[22] = 1; bmp[26] = 1; bmp[28] = 32;
    CHECK(probe_failure_unchanged(bmp, 54, ESP_VISION_LIBS_UNSUPPORTED));
    bmp[14] = 0;
    CHECK(probe_failure_unchanged(bmp, 54, ESP_VISION_LIBS_BACKEND_ERROR));
    bmp[14] = 40; bmp[28] = 24; bmp[18] = 1;
    CHECK(probe_failure_unchanged(bmp, 54, ESP_VISION_LIBS_BACKEND_ERROR));
    bmp[18] = 0;
    CHECK(probe_failure_unchanged(bmp, 54, ESP_VISION_LIBS_INVALID_ARGUMENT));
    bmp[18] = 1; bmp[2] = sizeof(bmp);
    esp_vision_libs_encoded_info_t bmp_info = {0};
    OK(esp_vision_libs_image_probe((esp_vision_libs_bytes_view_t) {
        bmp, sizeof(bmp)
    }, &bmp_info));
    CHECK(bmp_info.codec == ESP_VISION_LIBS_CODEC_BMP && bmp_info.width == 1 && bmp_info.height == 1);
    bmp[18] = 0; bmp[21] = 0x80; bmp[28] = 32;
    CHECK(probe_failure_unchanged(bmp, sizeof(bmp), ESP_VISION_LIBS_UNSUPPORTED));
    bmp[28] = 24;
    CHECK(probe_failure_unchanged(bmp, sizeof(bmp), ESP_VISION_LIBS_BACKEND_ERROR));
    const uint8_t jpeg_zero[] = {0xff, 0xd8, 0xff, 0xc0, 0, 11, 8, 0, 1, 0, 0, 1, 1, 0x11, 0};
    uint8_t probe_jpeg[sizeof(jpeg_zero) + 4];
    memcpy(probe_jpeg, jpeg_zero, sizeof(jpeg_zero));
    memcpy(probe_jpeg + sizeof(jpeg_zero), "\xff\xd9", 2);
    CHECK(probe_failure_unchanged(probe_jpeg, sizeof(jpeg_zero) + 2, ESP_VISION_LIBS_BACKEND_ERROR));
    memcpy(probe_jpeg + sizeof(jpeg_zero), "\xff\xda\0\2", 4);
    CHECK(probe_failure_unchanged(probe_jpeg, sizeof(probe_jpeg), ESP_VISION_LIBS_INVALID_ARGUMENT));
    memcpy(probe_jpeg + sizeof(jpeg_zero), "\xff\xc3\0\2", 4);
    CHECK(probe_failure_unchanged(probe_jpeg, sizeof(probe_jpeg), ESP_VISION_LIBS_UNSUPPORTED));
    CHECK(probe_failure_unchanged(probe_jpeg, sizeof(probe_jpeg) - 1, ESP_VISION_LIBS_BACKEND_ERROR));
    probe_jpeg[3] = 0xc2;
    probe_jpeg[10] = 2;
    memcpy(probe_jpeg + sizeof(jpeg_zero), "\xff\xda\0\2", 4);
    esp_vision_libs_encoded_info_t jpeg_info;
    OK(esp_vision_libs_image_probe((esp_vision_libs_bytes_view_t) {
        probe_jpeg, sizeof(probe_jpeg)
    }, &jpeg_info));
    CHECK(jpeg_info.codec == ESP_VISION_LIBS_CODEC_JPEG && jpeg_info.width == 2 && jpeg_info.height == 1);

    union {
        esp_vision_libs_encoded_info_t info;
        uint8_t bytes[sizeof(esp_vision_libs_encoded_info_t)];
    } probe_alias;
    memset(&probe_alias, 0xa5, sizeof(probe_alias));
    probe_alias.bytes[0] = 'B'; probe_alias.bytes[1] = 'M';
    uint8_t alias_before[sizeof(probe_alias)];
    memcpy(alias_before, &probe_alias, sizeof(probe_alias));
    CHECK(esp_vision_libs_image_probe((esp_vision_libs_bytes_view_t) {
        probe_alias.bytes, 2
    }, &probe_alias.info) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(!memcmp(&probe_alias, alias_before, sizeof(probe_alias)));
    uint8_t png_header[33] = {137, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R',
                              0, 0, 0, 1, 0, 0, 0, 1, 8, 7
                             };
    esp_vision_libs_encoded_info_t png_info = {0};
    OK(esp_vision_libs_image_probe((esp_vision_libs_bytes_view_t) {
        png_header, sizeof(png_header)
    }, &png_info));
    CHECK(png_info.codec == ESP_VISION_LIBS_CODEC_PNG && png_info.width == 1 && png_info.height == 1 &&
          png_info.decoded_format == ESP_VISION_LIBS_RGB565_LE);
    esp_vision_libs_context_config_t context_config = {0};
    context_config.workspace_internal_bytes = 65536;
    context_config.persistent_internal_limit = 131072;
    context_config.total_peak_internal_limit = 262144;
    esp_vision_libs_context_t context = NULL;
    s2_image_fixture_memory(&context_config);
    OK(esp_vision_libs_context_create(&context_config, &context));
    /* Portable graymap bytes are specified directly, including black NUL. */
    const uint8_t encoded[] = {'P', '5', '\n', '2', ' ', '2', '\n', '2', '5', '5', '\n', 0, 85, 170, 255};
    const esp_vision_libs_bytes_view_t bytes = {encoded, sizeof(encoded)};
    esp_vision_libs_encoded_info_t info = {0};
    OK(esp_vision_libs_image_probe(bytes, &info));
    CHECK(info.codec == ESP_VISION_LIBS_CODEC_PNM && info.width == 2 && info.height == 2);
    uint8_t decoded[8];
    memset(decoded, 0x6d, sizeof(decoded));
    esp_vision_libs_image_buffer_t destination = {decoded, 5, 2, 2, 3, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_decode_config_t decode = {.codec = ESP_VISION_LIBS_CODEC_PNM};
    esp_vision_libs_context_config_t decode_budget = context_config;
    decode_budget.workspace_psram_bytes = 0;
    OK(esp_vision_libs_image_decode_workspace(&info, destination.format, &decode_budget.workspace_internal_bytes));
    CHECK(decode_budget.workspace_internal_bytes > 0 && decode_budget.workspace_internal_bytes < 1024);
    esp_vision_libs_context_t decode_context = NULL;
    OK(esp_vision_libs_context_create(&decode_budget, &decode_context));
    OK(esp_vision_libs_image_decode(decode_context, bytes, &decode, &destination));
    OK(esp_vision_libs_context_destroy(&decode_context));
    CHECK(decoded[0] == 0 && decoded[1] == 85 && decoded[3] == 170 && decoded[4] == 255);
    CHECK(decoded[2] == 0x6d && decoded[5] == 0x6d);
    const esp_vision_libs_image_view_t image = {decoded, 5, 2, 2, 3, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_encode_config_t encode = {ESP_VISION_LIBS_CODEC_PNM, 0, ESP_VISION_LIBS_JPEG_AUTO};
    esp_vision_libs_bytes_buffer_t result = {NULL, 0, 0, 0};
    CHECK(esp_vision_libs_image_encode(context, &image, &encode, &result) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(result.size_bytes == 0 && result.required_bytes >= 4 && result.required_bytes <= 4096);
    uint8_t storage[4096];
    result.data = storage;
    result.capacity_bytes = sizeof(storage);
    OK(esp_vision_libs_image_encode(context, &image, &encode, &result));
    CHECK(result.size_bytes > 4 && result.size_bytes <= sizeof(storage));
    uint8_t round_trip[4] = {0};
    destination = (esp_vision_libs_image_buffer_t) {
        round_trip, 4, 2, 2, 2, ESP_VISION_LIBS_GRAY8
    };
    OK(esp_vision_libs_image_decode(context, (esp_vision_libs_bytes_view_t) {
        storage, result.size_bytes
    }, &decode, &destination));
    CHECK(round_trip[0] == 0 && round_trip[1] == 85 && round_trip[2] == 170 && round_trip[3] == 255);
    const esp_vision_libs_encode_config_t png = {ESP_VISION_LIBS_CODEC_PNG, 0, ESP_VISION_LIBS_JPEG_AUTO};
    CHECK(esp_vision_libs_image_encode(context, &image, &png, &result) == ESP_VISION_LIBS_UNSUPPORTED);
#if !ESP_VISION_LIBS_HAS_PNG_DECODE
    esp_vision_libs_decode_config_t png_decode = {.codec = ESP_VISION_LIBS_CODEC_PNG};
    CHECK(esp_vision_libs_image_decode(context, bytes, &png_decode, &destination) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    png_decode.png_background_set = true;
    CHECK(esp_vision_libs_image_decode(context, bytes, &png_decode, &destination) == ESP_VISION_LIBS_UNSUPPORTED);
#endif

    /* The fixed writer must accept capacity equal to the actual JPEG size,
     * preserve the caller buffers and detect a missing final byte. */
    const esp_vision_libs_image_view_t packed = {round_trip, 4, 2, 2, 2, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_encode_config_t jpeg = {ESP_VISION_LIBS_CODEC_JPEG, 60, ESP_VISION_LIBS_JPEG_AUTO};
    OK(esp_vision_libs_image_encode(context, &packed, &jpeg, &result));
    uint8_t fixed[4096];
    memset(fixed, 0x6d, sizeof(fixed));
    const size_t exact = result.size_bytes;
    CHECK(exact > 1 && exact < sizeof(fixed));
    esp_vision_libs_bytes_buffer_t bounded = {fixed, exact, 0, 0};
    OK(esp_vision_libs_jpeg_encode_into(&packed, jpeg.quality, jpeg.subsampling, &bounded));
    CHECK(bounded.data == fixed && bounded.capacity_bytes == exact && bounded.size_bytes == exact);
    CHECK(bounded.required_bytes == exact && memcmp(fixed, storage, exact) == 0);
    CHECK(fixed[exact] == 0x6d);
#if !CONFIG_ESP_VISION_LIBS_P4_JPEG_ENCODER
    esp_vision_libs_jpeg_encoder_t encoder = NULL;
    CHECK(esp_vision_libs_jpeg_encoder_create(4096, &encoder) == ESP_VISION_LIBS_UNSUPPORTED);
    CHECK(encoder == NULL);
    OK(esp_vision_libs_jpeg_encoder_encode_into(encoder, &packed, jpeg.quality, jpeg.subsampling, &bounded));
    CHECK(bounded.size_bytes == exact && bounded.required_bytes == exact && memcmp(fixed, storage, exact) == 0);
    OK(esp_vision_libs_jpeg_encoder_destroy(&encoder));
#endif
    jpeg_store_t store = {0};
    esp_vision_libs_bytes_buffer_t growing = {0};
    OK(esp_vision_libs_jpeg_encode_growing(&packed, NULL, NULL, &jpeg, jpeg_reserve, &store, &growing));
    CHECK(store.calls == 1 && growing.data == store.data && growing.size_bytes == exact &&
          memcmp(growing.data, fixed, exact) == 0);
    free(store.data);
    uint8_t decoded_jpeg[4] = {0};
    esp_vision_libs_image_buffer_t decoded_output = {decoded_jpeg, sizeof(decoded_jpeg), 2, 2, 2, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_transform_config_t identity = {
        .x_scale = 1, .y_scale = 1, .black_background = true, .alpha = 255, .rgb_channel = -1,
    };
    const esp_vision_libs_bytes_view_t input = {fixed, exact};
    OK(esp_vision_libs_image_transform_encoded(input, ESP_VISION_LIBS_GRAY8, NULL, &identity, &decoded_output));
    CHECK(decoded_jpeg[0] < decoded_jpeg[3]);
    store = (jpeg_store_t) {
        0
    };
    OK(esp_vision_libs_jpeg_transcode_growing(input, ESP_VISION_LIBS_GRAY8, NULL, NULL, &jpeg, jpeg_reserve, &store, &growing));
    CHECK(esp_vision_libs_jpeg_validate(growing.data, growing.size_bytes, 2, 2));
    free(store.data);

    _Alignas(uint32_t) uint8_t texture[64 * 64 * 2];
    uint32_t values = 123456789;
    for (size_t i = 0; i < sizeof(texture); ++i) {
        values = values * UINT32_C(1664525) + UINT32_C(1013904223);
        texture[i] = values >> 24;
    }
    const esp_vision_libs_image_view_t noisy = {texture, sizeof(texture), 63, 61, 126, ESP_VISION_LIBS_RGB565_LE};
    uint8_t noisy_fixed[8192];
    esp_vision_libs_bytes_buffer_t noisy_reference = {noisy_fixed, sizeof(noisy_fixed), 0, 0};
    OK(esp_vision_libs_jpeg_encode_into(&noisy, jpeg.quality, jpeg.subsampling, &noisy_reference));
    const esp_vision_libs_bytes_view_t colored_jpeg = {noisy_fixed, noisy_reference.size_bytes};
    const esp_vision_libs_decode_config_t decode_jpeg = {.codec = ESP_VISION_LIBS_CODEC_JPEG};
    uint8_t grayscale[61][64], expected_gray[61][64];
    memset(grayscale, 0x6d, sizeof(grayscale));
    memset(expected_gray, 0x6d, sizeof(expected_gray));
    esp_vision_libs_image_buffer_t gray_out = {&grayscale[0][0], sizeof(grayscale), 63, 61, 64, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t gray_reference = gray_out;
    gray_reference.data = &expected_gray[0][0];
    OK(esp_vision_libs_image_decode(context, colored_jpeg, &decode_jpeg, &gray_reference));
    const esp_vision_libs_rect_t full_image = {0, 0, 63, 61};
    OK(esp_vision_libs_image_transform_encoded(colored_jpeg, ESP_VISION_LIBS_GRAY8, &full_image, &identity, &gray_out));
    CHECK(memcmp(grayscale, expected_gray, sizeof(grayscale)) == 0);
    for (size_t y = 0; y < noisy.height; ++y) {
        CHECK(grayscale[y][63] == 0x6d);
    }
    esp_vision_libs_bytes_view_t broken_jpeg = colored_jpeg;
    --broken_jpeg.size_bytes;
    CHECK(esp_vision_libs_image_transform_encoded(broken_jpeg, ESP_VISION_LIBS_GRAY8, &full_image, &identity, &gray_out) != ESP_VISION_LIBS_OK);
    CHECK(memcmp(grayscale, expected_gray, sizeof(grayscale)) == 0);
    _Alignas(uint32_t) uint8_t color[61][128], expected_color[61][128];
    memset(color, 0x6d, sizeof(color));
    memset(expected_color, 0x6d, sizeof(expected_color));
    esp_vision_libs_image_buffer_t color_out = {color, sizeof(color), 63, 61, 128, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_image_buffer_t color_reference = color_out;
    color_reference.data = expected_color;
    OK(esp_vision_libs_image_decode(context, colored_jpeg, &decode_jpeg, &color_reference));
    OK(esp_vision_libs_image_transform_encoded(colored_jpeg, ESP_VISION_LIBS_RGB565_LE, &full_image, &identity, &color_out));
    CHECK(memcmp(color, expected_color, sizeof(color)) == 0);
    for (size_t y = 0; y < noisy.height; ++y) {
        CHECK(color[y][126] == 0x6d && color[y][127] == 0x6d);
    }
    CHECK(esp_vision_libs_image_transform_encoded(broken_jpeg, ESP_VISION_LIBS_RGB565_LE, &full_image, &identity, &color_out) != ESP_VISION_LIBS_OK);
    CHECK(memcmp(color, expected_color, sizeof(color)) == 0);
    const esp_vision_libs_rect_t top_left = {0, 0, 2, 3};
    uint8_t cropped[6] = {0};
    esp_vision_libs_image_buffer_t gray_crop = {cropped, sizeof(cropped), 2, 3, 2, ESP_VISION_LIBS_GRAY8};
    OK(esp_vision_libs_image_transform_encoded(colored_jpeg, ESP_VISION_LIBS_GRAY8, &top_left, &identity, &gray_crop));
    for (size_t y = 0; y < 3; ++y) {
        CHECK(memcmp(cropped + 2 * y, expected_gray[y], 2) == 0);
    }
    store = (jpeg_store_t) {
        .fail_at = 2
    };
    growing = (esp_vision_libs_bytes_buffer_t) {
        0
    };
    CHECK(esp_vision_libs_jpeg_encode_growing(&noisy, NULL, NULL, &jpeg, jpeg_reserve, &store, &growing) ==
          ESP_VISION_LIBS_NO_MEMORY);
    CHECK(store.calls == 2 && store.data && !growing.data && !growing.size_bytes);
    free(store.data);
    store = (jpeg_store_t) {
        0
    };
    OK(esp_vision_libs_jpeg_encode_growing(&noisy, NULL, NULL, &jpeg, jpeg_reserve, &store, &growing));
    CHECK(store.calls > 1 && esp_vision_libs_jpeg_validate(growing.data, growing.size_bytes, noisy.width, noisy.height));
    CHECK(growing.size_bytes == noisy_reference.size_bytes &&
          memcmp(growing.data, noisy_fixed, growing.size_bytes) == 0);
    free(store.data);
    for (unsigned exact_at = 1; exact_at <= 2; ++exact_at) {
        /* A grant can exceed the requested size. Use it to the last byte
         * without a speculative request that the caller would reject. */
        store = (jpeg_store_t) {
            .exact_capacity = noisy_reference.size_bytes, .exact_at = exact_at, .fail_at = exact_at + 1,
        };
        OK(esp_vision_libs_jpeg_encode_growing(&noisy, NULL, NULL, &jpeg, jpeg_reserve, &store, &growing));
        CHECK(store.calls == exact_at && growing.capacity_bytes == noisy_reference.size_bytes &&
              growing.size_bytes == noisy_reference.size_bytes &&
              memcmp(growing.data, noisy_fixed, growing.size_bytes) == 0);
        free(store.data);
    }

    const esp_vision_libs_image_view_t raw_inputs[] = {
        {texture, sizeof(texture), 63, 64, 126, ESP_VISION_LIBS_RGB565_LE},
        {texture, sizeof(texture), 64, 64, 8, ESP_VISION_LIBS_GRAY1},
        {texture, sizeof(texture), 64, 64, 64, ESP_VISION_LIBS_BAYER_BGGR8},
        {texture, sizeof(texture), 64, 64, 128, ESP_VISION_LIBS_YUYV422},
    };
    for (size_t i = 0; i < sizeof(raw_inputs) / sizeof(raw_inputs[0]); ++i) {
        store = (jpeg_store_t) {
            0
        };
        OK(esp_vision_libs_jpeg_encode_growing(&raw_inputs[i], NULL, NULL, &jpeg, jpeg_reserve, &store, &growing));
        CHECK(esp_vision_libs_jpeg_validate(growing.data, growing.size_bytes, raw_inputs[i].width, raw_inputs[i].height));
        free(store.data);
    }

    fixed[exact - 1] = 0x6d;
    bounded.capacity_bytes = exact - 1;
    CHECK(esp_vision_libs_jpeg_encode_into(&packed, jpeg.quality, jpeg.subsampling, &bounded) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(bounded.size_bytes == 0 && bounded.required_bytes == 0 && fixed[exact - 1] == 0x6d);
    bounded.size_bytes = 37;
    bounded.required_bytes = 53;
    CHECK(esp_vision_libs_jpeg_encode_into(&packed, 0, jpeg.subsampling, &bounded) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(bounded.size_bytes == 37 && bounded.required_bytes == 53);
    CHECK(esp_vision_libs_jpeg_encode_into(&packed, 101, jpeg.subsampling, &bounded) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(bounded.size_bytes == 37 && bounded.required_bytes == 53);
    CHECK(esp_vision_libs_jpeg_encode_into(&packed, jpeg.quality, (esp_vision_libs_subsampling_t)99, &bounded) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(bounded.size_bytes == 37 && bounded.required_bytes == 53);
    bounded.capacity_bytes = (size_t)INT_MAX + 1;
    CHECK(esp_vision_libs_jpeg_encode_into(&packed, jpeg.quality, jpeg.subsampling, &bounded) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(bounded.size_bytes == 37 && bounded.required_bytes == 53);
    bounded.capacity_bytes = exact - 1;
    esp_vision_libs_bytes_buffer_t alias = {round_trip, sizeof(round_trip), 37, 53};
    CHECK(esp_vision_libs_jpeg_encode_into(&packed, jpeg.quality, jpeg.subsampling, &alias) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(alias.size_bytes == 37 && alias.required_bytes == 53);
    CHECK(esp_vision_libs_jpeg_encode_into(&image, jpeg.quality, jpeg.subsampling, &bounded) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(bounded.size_bytes == 0 && bounded.required_bytes == 0);
    uint8_t rgb888[12] = {0};
    const esp_vision_libs_image_view_t unsupported = {rgb888, sizeof(rgb888), 2, 2, 6, ESP_VISION_LIBS_RGB888};
    bounded.size_bytes = 37;
    bounded.required_bytes = 53;
    CHECK(esp_vision_libs_jpeg_encode_into(&unsupported, jpeg.quality, jpeg.subsampling, &bounded) == ESP_VISION_LIBS_UNSUPPORTED);
    CHECK(bounded.size_bytes == 0 && bounded.required_bytes == 0);
    _Alignas(uint16_t) uint8_t rgb565_padded[12] = {0};
    const esp_vision_libs_image_view_t padded_rgb565 = {rgb565_padded, sizeof(rgb565_padded), 2, 2, 6, ESP_VISION_LIBS_RGB565_LE};
    bounded.size_bytes = 37;
    bounded.required_bytes = 53;
    CHECK(esp_vision_libs_jpeg_encode_into(&padded_rgb565, jpeg.quality, jpeg.subsampling, &bounded) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(bounded.size_bytes == 0 && bounded.required_bytes == 0);
    uint8_t odd_storage[9] = {0};
    uint8_t *odd_pixels = odd_storage + (((uintptr_t)odd_storage & 1) == 0);
    const esp_vision_libs_image_view_t odd_rgb565 = {odd_pixels, 8, 2, 2, 4, ESP_VISION_LIBS_RGB565_LE};
    bounded.size_bytes = 37;
    bounded.required_bytes = 53;
    CHECK(esp_vision_libs_jpeg_encode_into(&odd_rgb565, jpeg.quality, jpeg.subsampling, &bounded) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(bounded.size_bytes == 0 && bounded.required_bytes == 0);
    bounded.size_bytes = 37;
    bounded.required_bytes = 53;
    CHECK(evl_imlib_try_lock());
    const esp_vision_libs_status_t busy = esp_vision_libs_jpeg_encode_into(&packed, jpeg.quality, jpeg.subsampling, &bounded);
    evl_imlib_unlock();
    CHECK(busy == ESP_VISION_LIBS_BUSY);
    CHECK(bounded.size_bytes == 0 && bounded.required_bytes == 0);
    bounded = (esp_vision_libs_bytes_buffer_t) {
        NULL, 0, 37, 53
    };
    CHECK(esp_vision_libs_jpeg_encode_into(&packed, jpeg.quality, jpeg.subsampling, &bounded) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(bounded.size_bytes == 0 && bounded.required_bytes == 0);
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_CODEC_PASS");
    return 0;
}

typedef struct {
    image_t input;
    image_t output;
} gray_jpeg_edge_t;

static esp_vision_libs_status_t decode_gray_jpeg_edge(evl_imlib_scope_t *scope, void *user)
{
    (void)scope;
    gray_jpeg_edge_t *test = user;
    jpeg_decompress(&test->output, &test->input);
    return ESP_VISION_LIBS_OK;
}

static int jpeg_gray_partial_mcu(esp_vision_libs_context_t context)
{
    uint16_t pixels[16 * 8];
    for (unsigned y = 0; y < 8; ++y) {
        for (unsigned x = 0; x < 16; ++x) {
            pixels[y * 16 + x] = x < 8 ? 0xc942 + y : 0x45df - y;
        }
    }
    const esp_vision_libs_image_view_t source = {pixels, sizeof(pixels), 16, 8, 32, ESP_VISION_LIBS_RGB565_LE};
    uint8_t data[2048];
    esp_vision_libs_bytes_buffer_t encoded = {data, sizeof(data), 0, 0};
    OK(esp_vision_libs_jpeg_encode_into(&source, 87, ESP_VISION_LIBS_JPEG_422, &encoded));

    // One MCU has two Y blocks for both sampling layouts. Keep its scan bytes
    // unchanged while switching their layout and exposing a partial MCU.
    uint8_t *frame = NULL;
    for (size_t i = 2; i + 12 < encoded.size_bytes;) {
        CHECK(data[i] == 0xff);
        if (data[i + 1] == 0xc0) {
            frame = data + i;
            break;
        }
        CHECK(data[i + 1] != 0xda);
        const size_t length = (size_t)data[i + 2] * 256 + data[i + 3];
        CHECK(length >= 2 && length <= encoded.size_bytes - i - 2);
        i += 2 + length;
    }
    CHECK(frame && frame[11] == 0x21);

    const esp_vision_libs_decode_config_t config = {.codec = ESP_VISION_LIBS_CODEC_JPEG};
    const esp_vision_libs_bytes_view_t bytes = {data, encoded.size_bytes};
    const unsigned widths[] = {16, 8}, heights[] = {8, 16};
    const uint8_t sampling[] = {0x21, 0x12};
    enum { CANARY = 0xa5 };
    for (size_t i = 0; i < sizeof(sampling); ++i) {
        const unsigned width = widths[i], height = heights[i];
        const unsigned visible_width = width - 1, visible_height = height - 1;
        uint8_t reference[16 * 8], packed[16 * 8 + 16], padded[16 * 18];
        frame[6] = height;
        frame[8] = width;
        frame[11] = sampling[i];
        esp_vision_libs_image_buffer_t expected = {reference, sizeof(reference), width, height, width, ESP_VISION_LIBS_GRAY8};
        OK(esp_vision_libs_image_decode(context, bytes, &config, &expected));

        frame[6] = visible_height;
        frame[8] = visible_width;
        memset(packed, CANARY, sizeof(packed));
        gray_jpeg_edge_t edge = {
            .input = {.w = visible_width, .h = visible_height, .pixfmt = PIXFORMAT_JPEG, .size = bytes.size_bytes, .data = data},
            .output = {.w = visible_width, .h = visible_height, .pixfmt = PIXFORMAT_GRAYSCALE, .data = packed},
        };
        OK(evl_native_execute_temporary(65536, false, decode_gray_jpeg_edge, &edge));
        for (size_t j = visible_width * visible_height; j < sizeof(packed); ++j) {
            CHECK(packed[j] == CANARY);
        }

        memset(padded, CANARY, sizeof(padded));
        const size_t stride = width + 2;
        esp_vision_libs_image_buffer_t output = {padded, sizeof(padded), visible_width, visible_height, stride, ESP_VISION_LIBS_GRAY8};
        OK(esp_vision_libs_image_decode(context, bytes, &config, &output));
        for (unsigned y = 0; y < visible_height; ++y) {
            CHECK(memcmp(packed + y * visible_width, reference + y * width, visible_width) == 0);
            CHECK(memcmp(padded + y * stride, reference + y * width, visible_width) == 0);
            for (size_t x = visible_width; x < stride; ++x) {
                CHECK(padded[y * stride + x] == CANARY);
            }
        }
    }
    return 0;
}

int vision_libs_s2_codec_extended_contract(void)
{
    esp_vision_libs_context_config_t limits = {0};
    limits.workspace_internal_bytes = 262144;
    limits.persistent_internal_limit = 524288;
    limits.total_peak_internal_limit = 1048576;
    esp_vision_libs_context_t context = NULL;
    s2_image_fixture_memory(&limits);
    OK(esp_vision_libs_context_create(&limits, &context));
    CHECK(jpeg_gray_partial_mcu(context) == 0);
    uint8_t pixels[16 * 16], decoded[16 * 16];
    static uint8_t storage[8192];
    memset(pixels, 127, sizeof(pixels));
    const esp_vision_libs_image_view_t source = {pixels, sizeof(pixels), 16, 16, 16, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t destination = {decoded, sizeof(decoded), 16, 16, 16, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_codec_t formats[] = {ESP_VISION_LIBS_CODEC_BMP, ESP_VISION_LIBS_CODEC_JPEG};
    for (size_t codec = 0; codec < 2; ++codec) {
        const esp_vision_libs_encode_config_t encode = {formats[codec], formats[codec] == ESP_VISION_LIBS_CODEC_JPEG ? 90 : 0, ESP_VISION_LIBS_JPEG_AUTO};
        const esp_vision_libs_decode_config_t decode = {.codec = formats[codec]};
        esp_vision_libs_bytes_buffer_t bytes = {storage, sizeof(storage), 0, 0};
        OK(esp_vision_libs_image_encode(context, &source, &encode, &bytes));
        CHECK(bytes.size_bytes > 16 && bytes.size_bytes <= sizeof(storage));
        esp_vision_libs_encoded_info_t info = {0};
        OK(esp_vision_libs_image_probe((esp_vision_libs_bytes_view_t) {
            storage, bytes.size_bytes
        }, &info));
        CHECK(info.codec == formats[codec] && info.width == 16 && info.height == 16);
        memset(decoded, 0, sizeof(decoded));
        OK(esp_vision_libs_image_decode(context, (esp_vision_libs_bytes_view_t) {
            storage, bytes.size_bytes
        }, &decode, &destination));
        for (size_t i = 0; i < sizeof(decoded); ++i) {
            if (formats[codec] == ESP_VISION_LIBS_CODEC_BMP) {
                CHECK(decoded[i] == 127);
            } else {
                CHECK(decoded[i] >= 125 && decoded[i] <= 129);
            }
        }
        /* A header-only prefix is a recognized codec but no decodable image. */
        CHECK(esp_vision_libs_image_decode(context, (esp_vision_libs_bytes_view_t) {
            storage, 16
        }, &decode, &destination) != ESP_VISION_LIBS_OK);
        /* A subsequent valid operation proves error cleanup released locks. */
        OK(esp_vision_libs_image_decode(context, (esp_vision_libs_bytes_view_t) {
            storage, bytes.size_bytes
        }, &decode, &destination));
        if (decode.codec == ESP_VISION_LIBS_CODEC_JPEG) {
            // Isolate decode from encode and keep the workspace base address
            // fixed so the two measurements have the same alignment padding.
            esp_vision_libs_context_t measurement = NULL;
            OK(esp_vision_libs_context_create(&limits, &measurement));
            size_t peaks[2];
            uint16_t rgb[16 * 16];
            esp_vision_libs_image_buffer_t outputs[] = {
                destination, {rgb, sizeof(rgb), 16, 16, 32, ESP_VISION_LIBS_RGB565_LE},
            };
            for (size_t i = 0; i < 2; ++i) {
                OK(esp_vision_libs_image_decode(measurement, (esp_vision_libs_bytes_view_t) {
                    storage, bytes.size_bytes
                }, &decode, &outputs[i]));
                esp_vision_libs_memory_info_t memory;
                OK(esp_vision_libs_context_get_memory_info(measurement, &memory));
                peaks[i] = memory.workspace_internal_high_water + memory.workspace_psram_high_water;
            }
            OK(esp_vision_libs_context_destroy(&measurement));
            CHECK(peaks[1] == peaks[0] + sizeof(decoded));
            for (size_t i = 0; i < sizeof(rgb) / sizeof(*rgb); ++i) {
                CHECK(rgb[i] == rgb[0]);
            }
            CHECK(rgb[0] != 0 && rgb[0] != UINT16_MAX);
        }
    }
    /* A smooth two-axis ramp exercises AC coefficients and IDCT; a constant
     * image alone only tests the DC path. Quality 90 permits bounded loss. */
    for (unsigned y = 0; y < 16; ++y) {
        for (unsigned x = 0; x < 16; ++x) {
            pixels[y * 16 + x] = (uint8_t)(x * 8 + y * 4);
        }
    }
    const esp_vision_libs_encode_config_t ramp_encode = {ESP_VISION_LIBS_CODEC_JPEG, 90, ESP_VISION_LIBS_JPEG_AUTO};
    const esp_vision_libs_decode_config_t ramp_decode = {.codec = ESP_VISION_LIBS_CODEC_JPEG};
    esp_vision_libs_bytes_buffer_t ramp = {storage, sizeof(storage), 0, 0};
    OK(esp_vision_libs_image_encode(context, &source, &ramp_encode, &ramp));
    OK(esp_vision_libs_image_decode(context, (esp_vision_libs_bytes_view_t) {
        storage, ramp.size_bytes
    }, &ramp_decode, &destination));
    for (size_t i = 0; i < sizeof(decoded); ++i) {
        CHECK(abs((int)decoded[i] - (int)pixels[i]) <= 8);
    }
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_CODEC_EXTENDED_PASS");
    return 0;
}
