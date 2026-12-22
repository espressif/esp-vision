/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
// Auxiliary APIs do not dispatch pixel kernels. Report calls to a backend
// inside these queries as indirect hits, separately from operator samples.
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vision_libs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void evtest_reset(int enable);
extern unsigned evtest_hits(void);
extern unsigned evtest_mask(void);

enum {
    SIDE = 64,
    AREA = SIDE * SIDE,
    N = 30,
    BATCH = 64,
    // Native scratch reserves an aligned node and payload. The node is
    // four machine words plus flags padded to the next word.
    SCRATCH = 5 * sizeof(size_t) + 2 * 31,
};

#define HELPERS(X) \
    X(draw_image_workspace) X(draw_rectangle_workspace) X(image_buffer_as_view) \
    X(image_canny_workspace) X(image_decode_workspace) X(image_filter_workspace) \
    X(image_gaussian_workspace) X(image_gray3_workspace) X(image_histogram_workspace) \
    X(image_mask_workspace) X(image_probe) X(image_rgb565_mean3_workspace) \
    X(jpeg_validate) X(match_template_workspace)

#define ID(name) OP_ ## name,
typedef enum {
    HELPERS(ID)
    OP_COUNT
} helper_t;
#define NAME(name) #name,
static const char *const names[] = {HELPERS(NAME)};

typedef struct {
    uint8_t pixels[AREA];
    uint8_t rgb[2 * AREA];
    uint8_t jpeg[4 * AREA];
    esp_vision_libs_bytes_view_t encoded;
    esp_vision_libs_image_buffer_t dst;
    esp_vision_libs_image_view_t src, color, pattern;
    esp_vision_libs_operand_t operand;
    esp_vision_libs_encoded_info_t info;
    esp_vision_libs_transform_config_t transform;
    esp_vision_libs_gaussian_config_t gaussian;
    esp_vision_libs_histogram_config_t histogram;
    esp_vision_libs_template_config_t search;
} fixture_t;

typedef union {
    size_t bytes;
    esp_vision_libs_image_view_t view;
    esp_vision_libs_encoded_info_t info;
} result_t;

static esp_vision_libs_status_t query(helper_t op, const fixture_t *f, result_t *r)
{
    switch (op) {
    case OP_draw_image_workspace:
        return esp_vision_libs_draw_image_workspace(&f->dst, &f->operand, (esp_vision_libs_point_t) {
            0, 0
        },
        NULL, &f->transform, &r->bytes);
    case OP_draw_rectangle_workspace:
        return esp_vision_libs_draw_rectangle_workspace(&f->dst, &r->bytes);
    case OP_image_buffer_as_view:
        return esp_vision_libs_image_buffer_as_view(&f->dst, AREA, &r->view);
    case OP_image_canny_workspace:
        return esp_vision_libs_image_canny_workspace(&f->src, NULL, &r->bytes);
    case OP_image_decode_workspace:
        return esp_vision_libs_image_decode_workspace(&f->info, ESP_VISION_LIBS_GRAY8, &r->bytes);
    case OP_image_filter_workspace:
        return esp_vision_libs_image_filter_workspace(ESP_VISION_LIBS_FILTER_MEAN, &f->src, 2, NULL, &r->bytes);
    case OP_image_gaussian_workspace:
        return esp_vision_libs_image_gaussian_workspace(&f->src, &f->gaussian, &r->bytes);
    case OP_image_gray3_workspace:
        return esp_vision_libs_image_gray3_workspace(&f->src, &r->bytes);
    case OP_image_histogram_workspace:
        return esp_vision_libs_image_histogram_workspace(&f->src, &f->histogram, &r->bytes);
    case OP_image_mask_workspace:
        return esp_vision_libs_image_mask_workspace(&f->dst, &r->bytes);
    case OP_image_probe:
        return esp_vision_libs_image_probe(f->encoded, &r->info);
    case OP_image_rgb565_mean3_workspace:
        return esp_vision_libs_image_rgb565_mean3_workspace(&f->color, &r->bytes);
    case OP_jpeg_validate:
        r->bytes = esp_vision_libs_jpeg_validate(f->encoded.data, f->encoded.size_bytes, SIDE, SIDE);
        return ESP_VISION_LIBS_OK;
    case OP_match_template_workspace:
        return esp_vision_libs_match_template_workspace(&f->src, &f->pattern, NULL, &f->search, &r->bytes);
    default:
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
}

static bool verify(helper_t op, const fixture_t *f, const result_t *r)
{
    switch (op) {
    case OP_draw_image_workspace:
        return r->bytes == 3 * AREA + 2 * SIDE + 3 * SCRATCH;
    case OP_draw_rectangle_workspace:
        return r->bytes == 0;
    case OP_image_buffer_as_view:
        return r->view.data == f->pixels && r->view.size_bytes == AREA && r->view.width == SIDE &&
               r->view.height == SIDE && r->view.stride_bytes == SIDE && r->view.format == ESP_VISION_LIBS_GRAY8;
    case OP_image_canny_workspace:
        return r->bytes == 12 * SIDE + 15;
    case OP_image_decode_workspace: {
        // JPEG decoder state is ABI-dependent. Only the staging image
        // should grow when the same image is decoded to RGB565.
        size_t rgb = 0;
        return r->bytes > AREA && !esp_vision_libs_image_decode_workspace(&f->info, ESP_VISION_LIBS_RGB565_LE, &rgb) &&
               rgb == r->bytes + AREA;
    }
    case OP_image_filter_workspace:
        return r->bytes == 3 * SIDE;
    case OP_image_gaussian_workspace:
        return r->bytes == 2 * SIDE + 15;
    case OP_image_gray3_workspace:
        return r->bytes == 2 * SIDE;
    case OP_image_histogram_workspace:
        return r->bytes == 256 * sizeof(float) + SCRATCH;
    case OP_image_mask_workspace:
        return r->bytes == AREA / 8 + SCRATCH;
    case OP_image_probe:
        return r->info.codec == ESP_VISION_LIBS_CODEC_JPEG && r->info.width == SIDE &&
               r->info.height == SIDE && r->info.decoded_format == ESP_VISION_LIBS_GRAY8;
    case OP_image_rgb565_mean3_workspace:
        return r->bytes == 4 * SIDE;
    case OP_jpeg_validate:
        return r->bytes == 1 && !esp_vision_libs_jpeg_validate(f->jpeg, f->encoded.size_bytes, SIDE + 1, SIDE);
    case OP_match_template_workspace:
        return r->bytes == 8 * SIDE + 3;
    default:
        return false;
    }
}

static int compare(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static bool measure(helper_t op, const fixture_t *f, const fixture_t *backup)
{
    int ns[2][N];
    unsigned hits[2] = {0}, masks[2] = {0};
    result_t reference = {0};
    bool exact = true, guard = true, known = true;
    int status = 0;
    for (int i = -3; i < N; i++) {
        for (int j = 0; j < 2; j++) {
            const int arm = (i + j + 3) % 2;
            struct {
                size_t lo;
                result_t value;
                size_t hi;
            } out;
            memset(&out, 0xa5, sizeof(out));
            out.lo = out.hi = SIZE_MAX;
            evtest_reset(arm);
            const int64_t start = esp_timer_get_time();
            for (int k = 0; k < BATCH; k++) {
                const int rc = query(op, f, &out.value);
                if (rc) {
                    status = rc;
                }
            }
            const int64_t elapsed = esp_timer_get_time() - start;
            if (i >= 0) {
                ns[arm][i] = (elapsed * 1000 + BATCH / 2) / BATCH;
                hits[arm] += evtest_hits();
                masks[arm] |= evtest_mask();
            }
            known &= verify(op, f, &out.value);
            guard &= out.lo == SIZE_MAX && out.hi == SIZE_MAX && !memcmp(f, backup, sizeof(*f));
            if (i == -3 && !j) {
                memcpy(&reference, &out.value, sizeof(reference));
            } else {
                exact &= !memcmp(&reference, &out.value, sizeof(reference));
            }
        }
    }
    for (int arm = 0; arm < 2; arm++) {
        qsort(ns[arm], N, sizeof(int), compare);
    }
    const bool dispatch = !(hits[0] || hits[1] || masks[0] || masks[1]);
    const size_t bytes = op == OP_image_buffer_as_view || op == OP_image_probe || op == OP_jpeg_validate ?
                         0 : reference.bytes;
    printf("HELP name=%s n=%d batch=%d unit=ns a50=%d a95=%d b50=%d b95=%d ahit=%u bhit=%u amask=%u bmask=%u "
           "exact=%d guard=%d status=%d oracle=%d expect=0 dispatch=%d route=%s workspace=%zu\n",
           names[op], N, BATCH, ns[0][14], ns[0][28], ns[1][14], ns[1][28], hits[0], hits[1], masks[0], masks[1],
           exact, guard, status, known, dispatch, dispatch ? "cpu" : "indirect", bytes);
    return dispatch && !status && exact && guard && known;
}

void run_helpers(void)
{
    fixture_t *f = heap_caps_aligned_alloc(128, 2 * sizeof(*f), MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM);
    if (!f) {
        abort();
    }
    memset(f, 0, sizeof(*f));
    for (int i = 0; i < AREA; i++) {
        f->pixels[i] = i * 17 + 5 * (i / SIDE);
    }
    f->src = (esp_vision_libs_image_view_t) {
        f->pixels, AREA, SIDE, SIDE, SIDE, ESP_VISION_LIBS_GRAY8
    };
    f->dst = (esp_vision_libs_image_buffer_t) {
        f->pixels, AREA, SIDE, SIDE, SIDE, ESP_VISION_LIBS_GRAY8
    };
    f->color = (esp_vision_libs_image_view_t) {
        f->rgb, 2 * AREA, SIDE, SIDE, 2 * SIDE, ESP_VISION_LIBS_RGB565_LE
    };
    f->pattern = (esp_vision_libs_image_view_t) {
        f->rgb, 256, 16, 16, 16, ESP_VISION_LIBS_GRAY8
    };
    f->operand = (esp_vision_libs_operand_t) {
        .kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &f->color
    };
    f->transform = (esp_vision_libs_transform_config_t) {
        .x_scale = 1, .y_scale = 1, .rgb_channel = -1, .alpha = 255, .aspect = ESP_VISION_LIBS_ASPECT_EXPLICIT,
    };
    f->gaussian.common.radius = 1;
    f->gaussian.multiplier = 1;
    f->histogram.bin_count[0] = 256;
    f->search = (esp_vision_libs_template_config_t) {
        ESP_VISION_LIBS_SEARCH_EX, 0.8f, 1
    };
    f->info = (esp_vision_libs_encoded_info_t) {
        ESP_VISION_LIBS_CODEC_JPEG, SIDE, SIDE, ESP_VISION_LIBS_GRAY8
    };
    esp_vision_libs_bytes_buffer_t jpeg = {f->jpeg, sizeof(f->jpeg), 0, 0};
    evtest_reset(0);
    if (esp_vision_libs_jpeg_encode_into(&f->src, 70, ESP_VISION_LIBS_JPEG_AUTO, &jpeg)) {
        abort();
    }
    f->encoded = (esp_vision_libs_bytes_view_t) {
        f->jpeg, jpeg.size_bytes
    };
    memcpy(f + 1, f, sizeof(*f));
    unsigned failed = 0;
    for (helper_t op = 0; op < OP_COUNT; op++) {
        failed += !measure(op, f, f + 1);
        vTaskDelay(1);
    }
    free(f);
    evtest_reset(1);
    printf("HELP_END cases=%d failed=%u\n", OP_COUNT, failed);
    if (failed) {
        abort();
    }
}
