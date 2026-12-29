/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "operators.h"
#include "../../../../components/esp_vision_libs/src/backends/ppa/evl_ppa.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vision_libs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// Instrumentation is linked into the diagnostic image only.
extern void evtest_reset(int enable);
extern unsigned evtest_hits(void);
extern unsigned evtest_mask(void);

enum {
    REPEATS = 30,
    PREHEAT = 3,
    MAX_BYTES = 320 * 240 * 2,
    GUARD_BYTES = 128,
    CANARY = 0xa7,
    PIE = 1,
    PPA = 2,
};

typedef enum {
    POINTWISE,
    CONVERT,
    MEDIAN,
    ERODE,
    DILATE,
    OPENING,
    CLOSING,
    TOP_HAT,
    BLACK_HAT,
    BINARY,
    COMPACT,
    GAUSSIAN,
    SIMPLE,
    CANNY,
    HALF_AREA,
    MATCH,
    ORIENT,
    CLEAR,
    RECTANGLE,
    COMPOSITE,
} operation_t;

typedef esp_vision_libs_status_t (*point_fn_t)(
    esp_vision_libs_context_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_operand_t *,
    const esp_vision_libs_math_config_t *, esp_vision_libs_image_buffer_t *);

typedef struct {
    const char *name;
    operation_t op;
    esp_vision_libs_pixel_format_t input;
    esp_vision_libs_pixel_format_t output;
    unsigned backend;
    unsigned parameter;
    point_fn_t point;
} example_t;

#define G8 ESP_VISION_LIBS_GRAY8
#define RGB ESP_VISION_LIBS_RGB565_LE
#define BOTH(name, kind, hw) \
    {name ".gray", kind, G8, G8, hw, 0, NULL}, \
    {name ".rgb", kind, RGB, RGB, hw, 0, NULL}
#define PAIR(fn) \
    {#fn ".gray", POINTWISE, G8, G8, PIE, 0, esp_vision_libs_image_ ## fn}, \
    {#fn ".rgb", POINTWISE, RGB, RGB, PIE, 0, esp_vision_libs_image_ ## fn}
#define SRM(bits) \
    {"srm.gray." #bits, ORIENT, G8, G8, ((bits) & 5) ? PPA : 0, bits, NULL}, \
    {"srm.rgb." #bits, ORIENT, RGB, RGB, (bits) == 2 ? PIE : PPA, bits, NULL}

static const example_t examples[] = {
    PAIR( and),
    PAIR(nand),
    PAIR( or),
    PAIR(nor),
    PAIR(xor),
    PAIR(xnor),
    PAIR(add),
    PAIR(sub),
    PAIR(rsub),
    PAIR(min),
    PAIR(max),
    PAIR(difference),
    {"scalar.and.gray", POINTWISE, G8, G8, PIE, 1, esp_vision_libs_image_and},
    {"scalar.nand.gray", POINTWISE, G8, G8, PIE, 1, esp_vision_libs_image_nand},
    {"scalar.or.gray", POINTWISE, G8, G8, PIE, 1, esp_vision_libs_image_or},
    {"scalar.nor.gray", POINTWISE, G8, G8, PIE, 1, esp_vision_libs_image_nor},
    {"scalar.xor.gray", POINTWISE, G8, G8, PIE, 1, esp_vision_libs_image_xor},
    {"scalar.xnor.gray", POINTWISE, G8, G8, PIE, 1, esp_vision_libs_image_xnor},
    {"scalar.add.gray", POINTWISE, G8, G8, PIE, 1, esp_vision_libs_image_add},
    {"scalar.add.rgb", POINTWISE, RGB, RGB, PIE, 1, esp_vision_libs_image_add},
    {"scalar.sub.gray", POINTWISE, G8, G8, PIE, 1, esp_vision_libs_image_sub},
    {"scalar.sub.rgb", POINTWISE, RGB, RGB, PIE, 1, esp_vision_libs_image_sub},
    {"scalar.rsub.gray", POINTWISE, G8, G8, PIE, 1, esp_vision_libs_image_rsub},
    {"scalar.rsub.rgb", POINTWISE, RGB, RGB, PIE, 1, esp_vision_libs_image_rsub},
    {"scalar.min.gray", POINTWISE, G8, G8, PIE, 1, esp_vision_libs_image_min},
    {"scalar.min.rgb", POINTWISE, RGB, RGB, PIE, 1, esp_vision_libs_image_min},
    {"scalar.max.gray", POINTWISE, G8, G8, PIE, 1, esp_vision_libs_image_max},
    {"scalar.max.rgb", POINTWISE, RGB, RGB, PIE, 1, esp_vision_libs_image_max},
    {"scalar.difference.gray", POINTWISE, G8, G8, PIE, 1, esp_vision_libs_image_difference},
    {"scalar.difference.rgb", POINTWISE, RGB, RGB, PIE, 1, esp_vision_libs_image_difference},
    {"gray.rgb", CONVERT, G8, RGB, PIE, 0, NULL},
    {"rgb.gray", CONVERT, RGB, G8, PIE, 0, NULL},
    {"yuyv.gray", CONVERT, ESP_VISION_LIBS_YUYV422, G8, PIE, 0, NULL},
    {"yvyu.gray", CONVERT, ESP_VISION_LIBS_YVYU422, G8, PIE, 0, NULL},
    {"yuyv.rgb", CONVERT, ESP_VISION_LIBS_YUYV422, RGB, PIE, 0, NULL},
    {"yvyu.rgb", CONVERT, ESP_VISION_LIBS_YVYU422, RGB, PIE, 0, NULL},
    {"median", MEDIAN, G8, G8, PIE, 50, NULL},
    {"median25", MEDIAN, G8, G8, PIE, 25, NULL},
    {"median0", MEDIAN, G8, G8, 0, 0, NULL},
    BOTH("erode", ERODE, PIE),
    BOTH("dilate", DILATE, PIE),
    BOTH("open", OPENING, PIE),
    BOTH("close", CLOSING, PIE),
    BOTH("top_hat", TOP_HAT, PIE),
    BOTH("black_hat", BLACK_HAT, PIE),
    {"binary.gray", BINARY, G8, G8, PIE, 0, NULL},
    {"binary.gray.invert", COMPACT, G8, G8, PIE, 1, NULL},
    {"binary", BINARY, G8, ESP_VISION_LIBS_GRAY1, PIE, 0, NULL},
    {"binary.inplace", COMPACT, G8, ESP_VISION_LIBS_GRAY1, PIE, 0, NULL},
    {"gaussian", GAUSSIAN, G8, G8, PIE, 0, NULL},
    {"edges.simple", SIMPLE, G8, G8, PIE, 0, NULL},
    {"edges.canny", CANNY, G8, G8, PIE, 0, NULL},
    {"area.half", HALF_AREA, G8, G8, PIE, 0, NULL},
    {"template.15", MATCH, G8, G8, 0, 15, NULL},
    {"template.16", MATCH, G8, G8, PIE, 16, NULL},
    {"template.17", MATCH, G8, G8, 0, 17, NULL},
    {"template.31", MATCH, G8, G8, 0, 31, NULL},
    {"template.32", MATCH, G8, G8, PIE, 32, NULL},
    {"template.33", MATCH, G8, G8, 0, 33, NULL},
    {"template.64", MATCH, G8, G8, PIE, 64, NULL},
    {"template.128", MATCH, G8, G8, PIE, 128, NULL},
    {"composite.gray", COMPOSITE, G8, G8, PIE, 127, NULL},
    BOTH("fill.pie", RECTANGLE, PIE),
    BOTH("clear", CLEAR, PIE),
    {"fill.qvga.gray", RECTANGLE, G8, G8, PIE, 320, NULL},
    {"fill.qvga.rgb", RECTANGLE, RGB, RGB, PIE, 320, NULL},
    {"blend.rgb", COMPOSITE, RGB, RGB, PIE, 255, NULL},
    SRM(1),
    SRM(2),
    SRM(3),
    SRM(4),
    SRM(5),
    SRM(6),
    SRM(7),
};

typedef struct {
    esp_vision_libs_image_view_t src;
    esp_vision_libs_image_view_t other;
    esp_vision_libs_image_buffer_t dst;
    esp_vision_libs_template_result_t result;
} fixture_t;

static esp_vision_libs_status_t execute(esp_vision_libs_context_t ctx, const example_t *test, fixture_t *f)
{
    const esp_vision_libs_image_view_t *src = &f->src;
    esp_vision_libs_image_buffer_t *dst = &f->dst;
    const esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &f->other};
    esp_vision_libs_transform_config_t transform = {
        .x_scale = 1, .y_scale = 1, .black_background = true, .rgb_channel = -1, .alpha = 255,
    };
    const esp_vision_libs_morphology_config_t morph = {.radius = 1, .threshold = 4};
    const esp_vision_libs_draw_config_t draw = {.color = {199, 47, 113}, .thickness = 1, .fill = true};
    switch (test->op) {
    case POINTWISE: {
        if (test->parameter) {
            transform.aspect = ESP_VISION_LIBS_ASPECT_IGNORE;
        }
        const esp_vision_libs_math_config_t cfg = {.transform = transform};
        return test->point(ctx, src, &operand, &cfg, dst);
    }
    case CONVERT:
        return esp_vision_libs_image_convert(ctx, src, NULL, dst);
    case MEDIAN: {
        const esp_vision_libs_median_config_t cfg = {.common.radius = 1, .percentile = test->parameter * 0.01f};
        return esp_vision_libs_image_median(ctx, src, NULL, &cfg, dst);
    }
    case ERODE:
        return esp_vision_libs_image_erode(ctx, src, NULL, &morph, dst);
    case DILATE:
        return esp_vision_libs_image_dilate(ctx, src, NULL, &morph, dst);
    case OPENING:
        return esp_vision_libs_image_open(ctx, src, NULL, &morph, dst);
    case CLOSING:
        return esp_vision_libs_image_close(ctx, src, NULL, &morph, dst);
    case TOP_HAT:
        return esp_vision_libs_image_top_hat(ctx, src, NULL, &morph, dst);
    case BLACK_HAT:
        return esp_vision_libs_image_black_hat(ctx, src, NULL, &morph, dst);
    case BINARY:
    case COMPACT: {
        const esp_vision_libs_threshold_t threshold = {.low = {32}, .high = {166}};
        const esp_vision_libs_binary_config_t cfg = {.thresholds = {&threshold, 1, test->parameter != 0}};
        const esp_vision_libs_rect_t region = {16, 2, 273, 24};
        const esp_vision_libs_rect_t *roi = test->parameter == 319 ? &region : NULL;
        return esp_vision_libs_image_binary(ctx, src, roi, &cfg, dst);
    }
    case GAUSSIAN: {
        const esp_vision_libs_gaussian_config_t cfg = {.common.radius = 1, .multiplier = 1};
        return esp_vision_libs_image_gaussian(ctx, src, NULL, &cfg, dst);
    }
    case CANNY:
    case SIMPLE: {
        const esp_vision_libs_edges_config_t cfg = {
            .method = test->op == CANNY ? ESP_VISION_LIBS_EDGE_CANNY : ESP_VISION_LIBS_EDGE_SIMPLE,
            .low_threshold = 25, .high_threshold = 120,
        };
        return esp_vision_libs_image_edges(ctx, src, NULL, &cfg, dst);
    }
    case HALF_AREA: {
        const esp_vision_libs_resize_config_t cfg = {.interpolation = ESP_VISION_LIBS_AREA};
        return esp_vision_libs_image_resize(ctx, src, NULL, &cfg, dst);
    }
    case MATCH: {
        const esp_vision_libs_template_config_t cfg = {.method = ESP_VISION_LIBS_SEARCH_EX, .threshold = -1, .step = 4};
        return esp_vision_libs_match_template(ctx, src, &f->other, NULL, &cfg, &f->result);
    }
    case ORIENT:
        transform.mirror_x = test->parameter & 1;
        transform.mirror_y = test->parameter & 2;
        transform.transpose = test->parameter & 4;
        return esp_vision_libs_image_transform(ctx, src, NULL, &transform, dst);
    case CLEAR: {
        const esp_vision_libs_mask_config_t cfg = {0};
        return esp_vision_libs_draw_clear(ctx, dst, draw.color, &cfg);
    }
    case RECTANGLE: {
        const esp_vision_libs_rect_t rect = {0, 1, dst->width, dst->height - 2};
        return esp_vision_libs_draw_rectangle(ctx, dst, &rect, &draw);
    }
    case COMPOSITE:
        transform.alpha = test->parameter;
        transform.black_background = false;
        return esp_vision_libs_draw_image(ctx, dst, &operand, (esp_vision_libs_point_t) {
            0, 0
        }, NULL, &transform);
    }
    return ESP_VISION_LIBS_INVALID_ARGUMENT;
}

static size_t stride(unsigned width, esp_vision_libs_pixel_format_t format)
{
    if (format == ESP_VISION_LIBS_GRAY1) {
        return (width + 31) / 32 * 4;
    }
    return width * (format == G8 ? 1 : 2);
}

static void mark_bounds(uint8_t *data, size_t size)
{
    memset(data - GUARD_BYTES, CANARY, GUARD_BYTES);
    memset(data + size, CANARY, GUARD_BYTES);
}

static bool intact(const uint8_t *data, size_t size)
{
    for (size_t j = 0; j < GUARD_BYTES; ++j) {
        if ((data - GUARD_BYTES)[j] != CANARY || data[size + j] != CANARY) {
            return false;
        }
    }
    return true;
}

static int compare_int(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static bool check_result(const esp_vision_libs_template_result_t *a, const esp_vision_libs_template_result_t *b)
{
    return a->valid && b->valid && a->box.x == b->box.x && a->box.y == b->box.y &&
           a->box.width == b->box.width && a->box.height == b->box.height &&
           memcmp(&a->correlation, &b->correlation, sizeof(float)) == 0;
}

static bool measure(const example_t *test, unsigned offset, uint8_t *const *buffers)
{
    const bool boundary = test->op == BINARY && test->parameter > 1;
    const bool qvga = test->op == ORIENT || test->op == CLEAR ||
                      ((test->op == RECTANGLE || test->op == CONVERT) && test->parameter == 320) ||
                      (test->op == COMPOSITE && test->input == RGB);
    unsigned width = qvga ? 320 : 160;
    if (boundary) {
        width = test->parameter;
    }
    const unsigned height = width == 7 ? 1 : width == 320 ? 240 : 48;
    // The second hat pass operates entirely in aligned scratch even if the
    // original input was misaligned. Force a short span for this negative.
    if (offset && (test->op == TOP_HAT || test->op == BLACK_HAT)) {
        width = 16;
    }
    unsigned expected = offset ? 0 : test->backend;
    const bool gray_threshold = (test->op == BINARY || test->op == COMPACT) && test->output == G8;
    // The +4 B YUV and RGB rows have a common aligned body after six scalar pixels.
    const bool yuv_rgb = test->op == CONVERT && test->output == RGB &&
                         (test->input == ESP_VISION_LIBS_YUYV422 || test->input == ESP_VISION_LIBS_YVYU422);
    if (offset && (test->op == CLEAR || test->op == RECTANGLE || gray_threshold || yuv_rgb)) {
        expected = PIE;
    }
#if CONFIG_SPIRAM_SPEED == 250
    if (!offset && test->input == RGB && test->op == ORIENT && test->parameter == 2) {
        expected = PPA;
    }
#endif
    const bool transpose = test->op == ORIENT && (test->parameter & 4);
    const unsigned scale = test->op == HALF_AREA ? 2 : 1;
    const unsigned out_w = (transpose ? height : width) / scale;
    const unsigned out_h = (transpose ? width : height) / scale;
    const bool scalar = test->op == POINTWISE && test->parameter;
    const unsigned rhs_w = scalar ? 1 : test->op == MATCH ? test->parameter : width;
    const unsigned rhs_h = scalar ? 1 : test->op == MATCH ? 16 : height;
    const unsigned padding = boundary && width == 319 ? 17 : 0;
    const size_t in_bytes = (stride(width, test->input) + padding) * height;
    const size_t rhs_bytes = stride(rhs_w, test->input) * rhs_h;
    const size_t out_bytes = (stride(out_w, test->output) + padding) * out_h;
    const uint8_t *seed = buffers[0];
    const uint8_t *rhs_seed = buffers[1];
    uint8_t *left = buffers[2] + GUARD_BYTES + offset;
    uint8_t *right = buffers[3] + GUARD_BYTES + offset;
    uint8_t *out = test->op == COMPACT ? left : buffers[4] + GUARD_BYTES + offset;
    uint8_t *reference = buffers[5];
    fixture_t f = {
        .src = {left, in_bytes, width, height, stride(width, test->input) + padding, test->input},
        .other = {right, rhs_bytes, rhs_w, rhs_h, stride(rhs_w, test->input), test->input},
        .dst = {out, out_bytes, out_w, out_h, stride(out_w, test->output) + padding, test->output},
    };
    const esp_vision_libs_context_config_t limits = {
        .workspace_psram_bytes = 64 * 1024,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t ctx[2] = {0};
    esp_vision_libs_memory_info_t mem[2] = {0};
    int cold[2] = {0};
    int times[2][REPEATS] = {0};
    unsigned hits[2] = {0};
    unsigned mask[2] = {0};
    bool guard = true;
    bool exact = true;
    bool dispatch = true;
    esp_vision_libs_status_t status = esp_vision_libs_context_create(&limits, &ctx[0]);
    if (status == ESP_VISION_LIBS_OK) {
        status = esp_vision_libs_context_create(&limits, &ctx[1]);
    }
    mark_bounds(left, in_bytes);
    mark_bounds(right, rhs_bytes);
    if (out != left) {
        mark_bounds(out, out_bytes);
    }
    for (int i = -PREHEAT; i < REPEATS && status == ESP_VISION_LIBS_OK; i++) {
        esp_vision_libs_template_result_t result = {0};
        for (int j = 0; j < 2; j++) {
            // Reuse *identical* addresses for both paths. Alternate which
            // arm runs first and keep setup, copies and checks out of timing.
            const int arm = (i + PREHEAT + j) % 2;
            memcpy(left, seed, in_bytes);
            memcpy(right, rhs_seed, rhs_bytes);
            if (out != left) {
                memcpy(out, seed, out_bytes);
            }
            f.result = (esp_vision_libs_template_result_t) {
                0
            };
            evtest_reset(arm);
            const int64_t start = esp_timer_get_time();
            status = execute(ctx[arm], test, &f);
            const int us = esp_timer_get_time() - start;
            const unsigned count = evtest_hits();
            const unsigned backend = evtest_mask();
            if (status != ESP_VISION_LIBS_OK) {
                exact = false;
                break;
            }
            const unsigned want = arm ? expected : 0;
            dispatch &= backend == want && (count != 0) == (want != 0);
            if (i == -PREHEAT) {
                cold[arm] = us;
            }
            if (i >= 0) {
                times[arm][i] = us;
                hits[arm] += count;
                mask[arm] |= backend;
            }
            guard &= intact(left, in_bytes) && intact(right, rhs_bytes) &&
                     (out == left || intact(out, out_bytes)) &&
                     !memcmp(right, rhs_seed, rhs_bytes);
            const size_t skip = out == left ? out_bytes : 0;
            guard &= !memcmp(left + skip, seed + skip, in_bytes - skip);
            if (!j) {
                memcpy(reference, out, out_bytes);
                result = f.result;
            } else {
                exact &= !memcmp(reference, out, out_bytes);
                if (test->op == MATCH) {
                    exact &= check_result(&result, &f.result);
                }
            }
        }
        if (i % 8 == 0) {
            vTaskDelay(1);
        }
    }
    for (int arm = 0; arm < 2; arm++) {
        qsort(times[arm], REPEATS, sizeof(int), compare_int);
        if (ctx[arm]) {
            if (esp_vision_libs_context_get_memory_info(ctx[arm], &mem[arm]) != ESP_VISION_LIBS_OK ||
                    !mem[arm].accounting_complete) {
                mem[arm].accounting_complete = false;
            }
            if (esp_vision_libs_context_destroy(&ctx[arm]) != ESP_VISION_LIBS_OK) {
                abort();
            }
        }
    }
    const int p50 = (REPEATS - 1) / 2;
    const int p95 = (95 * REPEATS - 1) / 100;
    printf("OP name=%s offset=%u w=%u h=%u n=%d a50=%d a95=%d b50=%d b95=%d ahit=%u bhit=%u "
           "amask=%u bmask=%u exact=%d guard=%d status=%d expect=%u dispatch=%d aw=%zu bw=%zu complete=%d acold=%d bcold=%d\n",
           test->name, offset, width, height, status == ESP_VISION_LIBS_OK ? REPEATS : 0,
           times[0][p50], times[0][p95], times[1][p50], times[1][p95], hits[0], hits[1],
           mask[0], mask[1], exact, guard, (int)status, expected, dispatch,
           mem[0].workspace_psram_high_water, mem[1].workspace_psram_high_water,
           mem[0].accounting_complete && mem[1].accounting_complete, cold[0], cold[1]);
    return exact && guard && dispatch && status == ESP_VISION_LIBS_OK;
}

void run_operators(void)
{
    uint8_t *buffers[6] = {0};
    size_t allocated = 0;
    unsigned total = 0;
    unsigned failed = 0;
    while (allocated < sizeof(buffers) / sizeof(buffers[0])) {
        buffers[allocated] = heap_caps_aligned_alloc(GUARD_BYTES, MAX_BYTES + 3 * GUARD_BYTES,
                                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!buffers[allocated]) {
            printf("OP_ALLOC_FAIL buffer=%zu\n", allocated);
            failed++;
            goto cleanup;
        }
        allocated++;
    }
    // Two repeatable, distinct inputs with broad channel coverage.
    uint32_t random = 0x87545131;
    for (size_t j = 0; j < 2; ++j) {
        for (size_t i = 0; i < MAX_BYTES; ++i) {
            random = random * 1664525U + 1013904223U;
            buffers[j][i] = random >> 24;
        }
    }
    for (size_t k = 0; k < sizeof(examples) / sizeof(examples[0]); k++) {
        failed += !measure(&examples[k], 0, buffers);
        ++total;
        if (examples[k].backend) {
            failed += !measure(&examples[k], 4, buffers);
            ++total;
        }
    }
    static const example_t edges[] = {
        {"binary.tiny", BINARY, G8, G8, 0, 7, NULL},
        {"binary.tail159", BINARY, G8, G8, PIE, 159, NULL},
        {"binary.stride.roi319", BINARY, G8, G8, PIE, 319, NULL},
        {"binary.aligned320", BINARY, G8, G8, PIE, 320, NULL},
        {"binary.tail321", BINARY, G8, G8, PIE, 321, NULL},
    };
    for (unsigned i = 0; i < sizeof(edges) / sizeof(edges[0]); ++i) {
        failed += !measure(&edges[i], 0, buffers);
        ++total;
    }
    failed += !measure(&edges[3], 2, buffers);
    ++total;
    // Reserve without starting camera DMA. Test that neither a reservation
    // nor a failed stop hands the peripheral to an image operation.
    example_t reserved = {"srm.reserved", ORIENT, RGB, RGB, 0, 5, NULL};
    evl_ppa_camera_reserve();
    failed += !measure(&reserved, 0, buffers);
    evl_ppa_camera_release(true);
    reserved.name = "srm.released";
    reserved.backend = PPA;
    failed += !measure(&reserved, 0, buffers);
    evl_ppa_camera_reserve();
    evl_ppa_camera_release(false);
    reserved.name = "srm.uncertain";
    reserved.backend = 0;
    failed += !measure(&reserved, 0, buffers);
    total += 3;
    // Match the packed 320x240 YUYV benchmark in the component README.
    static const example_t yuv[] = {
        {"yuyv.qvga.rgb", CONVERT, ESP_VISION_LIBS_YUYV422, RGB, PIE, 320, NULL},
        {"yvyu.qvga.rgb", CONVERT, ESP_VISION_LIBS_YVYU422, RGB, PIE, 320, NULL},
    };
    for (unsigned i = 0; i < sizeof(yuv) / sizeof(yuv[0]); ++i) {
        failed += !measure(&yuv[i], 0, buffers);
        failed += !measure(&yuv[i], 4, buffers);
        total += 2;
    }
cleanup:
    evtest_reset(1);
    while (allocated) {
        free(buffers[--allocated]);
    }
    printf("OP_END cases=%u failed=%u\n", total, failed);
    if (failed) {
        abort();
    }
}
