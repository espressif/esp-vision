/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vision_libs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef VISION_S3_TRACE
void run_helpers(void);
void run_software(void);
void cp3_admission(void);
void evtest_reset(int enable);
unsigned evtest_hits(void);
unsigned evtest_mask(void);
unsigned evtest_blocks(void);
#define ARMS 2
#define MODE "D"
#else
#define ARMS 1
#if CONFIG_ESP_VISION_LIBS_S3_PIXEL_PIE
#define MODE "B"
#else
#define MODE "A"
#endif
#endif

enum { N = 30, WARM = 3, PAD = 64, LIMIT = 320 * 240 * 2, CANARY = 0xa7 };
enum op {
    POINT, CONVERT, RESIZE, TRANSFORM, PACK, BINARY, MEDIAN, ERODE, DILATE, OPEN, CLOSE,
    TOP_HAT, BLACK_HAT, SIMPLE, CANNY, GAUSSIAN, INVERT, AREA, FILL, COPY
};
typedef esp_vision_libs_status_t (*point_fn)(esp_vision_libs_context_t, const esp_vision_libs_image_view_t *,
                                             const esp_vision_libs_operand_t *, const esp_vision_libs_math_config_t *,
                                             esp_vision_libs_image_buffer_t *);

typedef struct {
    const char *name;
    enum op op;
    esp_vision_libs_pixel_format_t input, output;
    unsigned mask;
    point_fn point;
    unsigned param;
} test_t;

#define G ESP_VISION_LIBS_GRAY8
#define R ESP_VISION_LIBS_RGB565_LE
#define BITMAP ESP_VISION_LIBS_GRAY1
#define FLAG(i) (1U << (i))
#define E FLAG(15)
#define D FLAG(16)
#define PAIR(fn, i) \
    {#fn ".gray", POINT, G, G, (i) < 6 ? FLAG(i) : 0, esp_vision_libs_image_ ## fn, 0}, \
    {#fn ".rgb", POINT, R, R, FLAG(i), esp_vision_libs_image_ ## fn, 0}, \
    {"scalar." #fn ".gray", POINT, G, G, 0, esp_vision_libs_image_ ## fn, 1}, \
    {"scalar." #fn ".rgb", POINT, R, R, 0, esp_vision_libs_image_ ## fn, 1}
#define COLOR(name, kind) \
    {name ".gray.rgb", kind, G, R, FLAG(12), NULL, 0}, {name ".rgb.gray", kind, R, G, FLAG(13), NULL, 0}
#define MORPH(name, op, mask) \
    {name ".gray", op, G, G, mask, NULL, 0}, {name ".gray.sparse", op, G, G, mask, NULL, 1}, \
    {name ".rgb", op, R, R, 0, NULL, 0}

static const test_t cases[] = {
    PAIR( and, 0), PAIR(nand, 1), PAIR( or, 2), PAIR(nor, 3), PAIR(xor, 4), PAIR(xnor, 5),
    PAIR(add, 6), PAIR(sub, 7), PAIR(rsub, 8), PAIR(min, 9), PAIR(max, 10), PAIR(difference, 11),
    COLOR("convert", CONVERT), COLOR("resize", RESIZE), COLOR("transform", TRANSFORM),
    {"yuyv.gray", CONVERT, ESP_VISION_LIBS_YUYV422, G, FLAG(19), NULL, 0},
    {"yvyu.gray", CONVERT, ESP_VISION_LIBS_YVYU422, G, FLAG(19), NULL, 0},
    {"yuyv.rgb", CONVERT, ESP_VISION_LIBS_YUYV422, R, 0, NULL, 0},
    {"yvyu.rgb", CONVERT, ESP_VISION_LIBS_YVYU422, R, 0, NULL, 0},
    {"invert.gray", INVERT, G, G, 0, NULL, 0}, {"invert.rgb", INVERT, R, R, 0, NULL, 0},
    {"binary.gray", BINARY, G, G, 0, NULL, 0}, {"binary.gray.invert", BINARY, G, G, 0, NULL, 1},
    {"pack", PACK, G, BITMAP, FLAG(14), NULL, 0}, {"pack.invert", PACK, G, BITMAP, FLAG(14), NULL, 1},
    {"pack.inplace", PACK, G, BITMAP, FLAG(14), NULL, 2},
    {"pack.multi", PACK, G, BITMAP, 0, NULL, 3},
    {"median", MEDIAN, G, G, FLAG(17), NULL, 50}, {"median25", MEDIAN, G, G, 0, NULL, 25},
    MORPH("erode", ERODE, E), MORPH("dilate", DILATE, D),
    MORPH("open", OPEN, E | D), MORPH("close", CLOSE, E | D),
    MORPH("top_hat", TOP_HAT, E | D), MORPH("black_hat", BLACK_HAT, E | D),
    {"edges.simple", SIMPLE, G, G, E, NULL, 0}, {"edges.canny", CANNY, G, G, 0, NULL, 0},
    {"gaussian", GAUSSIAN, G, G, 0, NULL, 0}, {"gray.area", AREA, G, G, 0, NULL, 0},
    {"fill.gray", FILL, G, G, 0, NULL, 0}, {"fill.rgb", FILL, R, R, 0, NULL, 0}, {"copy.rgb", COPY, R, R, 0, NULL, 0},
};

static esp_vision_libs_status_t execute(const test_t *t, esp_vision_libs_context_t ctx, esp_vision_libs_image_view_t *src,
                                        esp_vision_libs_image_view_t *rhs, esp_vision_libs_image_buffer_t *dst)
{
    const esp_vision_libs_morphology_config_t morph = {.radius = 1, .threshold = 4};
    const esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = rhs};
    esp_vision_libs_transform_config_t tr = {
        .x_scale = 1, .y_scale = 1, .black_background = true, .rgb_channel = -1, .alpha = 255,
    };
    switch (t->op) {
    case POINT: {
        if (t->param) {
            tr.aspect = ESP_VISION_LIBS_ASPECT_IGNORE;
        }
        const esp_vision_libs_math_config_t cfg = {.transform = tr};
        return t->point(ctx, src, &operand, &cfg, dst);
    }
    case CONVERT:
        return esp_vision_libs_image_convert(ctx, src, NULL, dst);
    case TRANSFORM:
        return esp_vision_libs_image_transform(ctx, src, NULL, &tr, dst);
    case RESIZE:
    case AREA: {
        const esp_vision_libs_resize_config_t cfg = {t->op == AREA ? ESP_VISION_LIBS_AREA : ESP_VISION_LIBS_NEAREST};
        return esp_vision_libs_image_resize(ctx, src, NULL, &cfg, dst);
    }
    case PACK:
    case BINARY: {
        const esp_vision_libs_threshold_t range[] = {
            {.low = {32}, .high = {166}}, {.low = {195}, .high = {237}}
        };
        const esp_vision_libs_binary_config_t cfg = {.thresholds = {range, t->param == 3 ? 2 : 1, t->param == 1}};
        return esp_vision_libs_image_binary(ctx, src, NULL, &cfg, dst);
    }
    case INVERT: {
        const esp_vision_libs_mask_config_t cfg = {0};
        return esp_vision_libs_image_invert(ctx, src, NULL, &cfg, dst);
    }
    case MEDIAN: {
        const esp_vision_libs_median_config_t cfg = {.common.radius = 1, .percentile = t->param * 0.01f};
        return esp_vision_libs_image_median(ctx, src, NULL, &cfg, dst);
    }
    case ERODE:
        return esp_vision_libs_image_erode(ctx, src, NULL, &morph, dst);
    case DILATE:
        return esp_vision_libs_image_dilate(ctx, src, NULL, &morph, dst);
    case OPEN:
        return esp_vision_libs_image_open(ctx, src, NULL, &morph, dst);
    case CLOSE:
        return esp_vision_libs_image_close(ctx, src, NULL, &morph, dst);
    case TOP_HAT:
        return esp_vision_libs_image_top_hat(ctx, src, NULL, &morph, dst);
    case BLACK_HAT:
        return esp_vision_libs_image_black_hat(ctx, src, NULL, &morph, dst);
    case SIMPLE:
    case CANNY: {
        const esp_vision_libs_edges_config_t cfg = {
            .method = t->op == SIMPLE ? ESP_VISION_LIBS_EDGE_SIMPLE : ESP_VISION_LIBS_EDGE_CANNY,
            .low_threshold = 25, .high_threshold = 120,
        };
        return esp_vision_libs_image_edges(ctx, src, NULL, &cfg, dst);
    }
    case GAUSSIAN: {
        const esp_vision_libs_gaussian_config_t cfg = {.common.radius = 1, .multiplier = 1};
        return esp_vision_libs_image_gaussian(ctx, src, NULL, &cfg, dst);
    }
    case FILL: {
        const esp_vision_libs_rect_t rect = {0, 0, 160, 48};
        const esp_vision_libs_draw_config_t cfg = {.color = {199, 47, 113}, .thickness = 1, .fill = true};
        return esp_vision_libs_draw_rectangle(ctx, dst, &rect, &cfg);
    }
    case COPY:
        tr.black_background = false;
        return esp_vision_libs_draw_image(ctx, dst, &operand, (esp_vision_libs_point_t) {
            0, 0
        }, NULL, &tr);
    }
    return ESP_VISION_LIBS_INVALID_ARGUMENT;
}

static unsigned pitch(unsigned w, esp_vision_libs_pixel_format_t format)
{
    return format == BITMAP ? (w + 31) / 32 * 4 : format == G ? w : 2 * w;
}

static bool guard(const uint8_t *p, size_t n)
{
    for (unsigned i = 0; i < PAD; ++i) {
        if ((p - PAD)[i] != CANARY || p[n + i] != CANARY) {
            return false;
        }
    }
    return true;
}

static int order(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static uint32_t checksum(const uint8_t *data, size_t n)
{
    uint32_t hash = 2166136261U;
    while (n--) {
        hash = (hash ^ *data++) * 16777619U;
    }
    return hash;
}

static size_t available(unsigned caps)
{
    return heap_caps_get_free_size(caps | MALLOC_CAP_8BIT);
}

static bool measure(const test_t *t, unsigned w, unsigned h, unsigned offset, unsigned padding, unsigned soak,
                    uint8_t **storage)
{
    const unsigned step = t->op == AREA ? 2 : 1;
    const bool compact = t->op == PACK && t->param == 2;
    const bool scalar = t->op == POINT && t->param;
    const unsigned in_pitch = pitch(w, t->input) + padding;
    const unsigned out_pitch = pitch(w / step, t->output) + (t->output == BITMAP ? 0 : padding);
    const unsigned size = in_pitch * h;
    const unsigned rhs_size = scalar ? pitch(1, t->input) : size;
    const unsigned out_size = out_pitch * (h / step);
    if (size > LIMIT || out_size > LIMIT || offset > PAD) {
        return false;
    }
    uint8_t *seed = storage[0], *other = storage[1], *reference = storage[2];
    uint8_t *left = storage[3] + PAD + offset, *right = storage[4] + PAD + offset;
    uint8_t *out = compact ? left : storage[5] + PAD + offset;
    const bool sparse = t->op >= ERODE && t->op <= BLACK_HAT && t->param;
    for (unsigned i = 0; i < size; ++i) {
        uint8_t value = (uint8_t)(i * 37 + 53);
        seed[i] = sparse && value < 128 ? 0 : value;
        other[i] = (uint8_t)(i * 71 + 97);
    }
    for (int i = 3; i < 6; ++i) {
        memset(storage[i], CANARY, 3 * PAD + (i == 3 ? size : i == 4 ? rhs_size : out_size));
    }
    esp_vision_libs_image_view_t src = {left, size, w, h, in_pitch, t->input};
    esp_vision_libs_image_view_t rhs = {
        right, rhs_size, scalar ? 1 : w, scalar ? 1 : h, scalar ? rhs_size : in_pitch, t->input,
    };
    esp_vision_libs_image_buffer_t dst = {out, out_size, w / step, h / step, out_pitch, t->output};
    const esp_vision_libs_context_config_t limits = {
        .workspace_psram_bytes = 128 * 1024,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t ctx[ARMS] = {0};
    esp_vision_libs_memory_info_t mem[ARMS] = {0};
#ifdef VISION_S3_PACK_BENCHMARK
    enum { MAX_SAMPLES = 100 };
    const int samples = t->op == PACK && w == 319 && h == 48 ? MAX_SAMPLES : N;
#else
    enum { MAX_SAMPLES = N, samples = N };
#endif
    int times[ARMS][MAX_SAMPLES] = {0}, cold[ARMS] = {0};
    unsigned hits[ARMS] = {0}, mask[ARMS] = {0}, blocks[ARMS] = {0};
    unsigned expected = offset ? 0 : t->mask;
    // Hat output is written via a separate aligned intermediate on the second pass.
    if (offset && w >= 48 && t->input == G && (t->op == TOP_HAT || t->op == BLACK_HAT)) {
        expected = t->op == TOP_HAT ? D : E;
    }
    bool exact = true, intact = true, dispatch = true, initialized = false;
    const size_t before_i = available(MALLOC_CAP_INTERNAL), before_p = available(MALLOC_CAP_SPIRAM);
    esp_vision_libs_status_t status = ESP_VISION_LIBS_OK;
    for (unsigned i = 0; i < ARMS && !status; ++i) {
        status = esp_vision_libs_context_create(&limits, &ctx[i]);
    }
    const size_t begin_i = available(MALLOC_CAP_INTERNAL), begin_p = available(MALLOC_CAP_SPIRAM);
    if (heap_caps_monitor_local_minimum_free_size_start() != ESP_OK) {
        abort();
    }
    const int repeats = samples + (int)soak;
    for (int i = -WARM; !status && i < repeats; ++i) {
        for (int j = 0; j < ARMS; ++j) {
            int arm = (i + WARM + j) % ARMS;
            memcpy(left, seed, size);
            memcpy(right, other, rhs_size);
            if (!compact) {
                memset(out, 0x59, out_size);
            }
#ifdef VISION_S3_TRACE
            evtest_reset(arm);
#endif
            int64_t start = esp_timer_get_time();
            status = execute(t, ctx[arm], &src, &rhs, &dst);
            int elapsed = (int)(esp_timer_get_time() - start);
            if (status) {
                exact = false;
                break;
            }
#ifdef VISION_S3_TRACE
            unsigned want = arm ? expected : 0;
            dispatch &= evtest_mask() == want && (evtest_hits() > 0) == (want != 0) &&
                        (evtest_blocks() > 0) == (want != 0);
            if (i >= 0) {
                hits[arm] += evtest_hits();
                mask[arm] |= evtest_mask();
                blocks[arm] += evtest_blocks();
            }
#endif
            if (i == -WARM) {
                cold[arm] = elapsed;
            } else if (i >= 0 && i < samples) {
                times[arm][i] = elapsed;
            }
            unsigned skip = compact ? out_size : 0;
            intact &= guard(left, size) && guard(right, rhs_size) && (compact || guard(out, out_size)) &&
                      !memcmp(right, other, rhs_size) && !memcmp(left + skip, seed + skip, size - skip);
            if (!initialized) {
                memcpy(reference, out, out_size);
                initialized = true;
            } else {
                exact &= !memcmp(out, reference, out_size);
            }
        }
        if (!(i % 8)) {
            vTaskDelay(1);
        }
    }
    const size_t low_i = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const size_t low_p = heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (heap_caps_monitor_local_minimum_free_size_stop() != ESP_OK) {
        abort();
    }
    for (unsigned arm = 0; arm < ARMS; ++arm) {
        if (ctx[arm] && (esp_vision_libs_context_get_memory_info(ctx[arm], &mem[arm]) ||
                         esp_vision_libs_context_destroy(&ctx[arm]))) {
            abort();
        }
        qsort(times[arm], samples, sizeof(int), order);
    }
    const int delta_i = (int)before_i - (int)available(MALLOC_CAP_INTERNAL);
    const int delta_p = (int)before_p - (int)available(MALLOC_CAP_SPIRAM);
    for (unsigned arm = 0; arm < ARMS; ++arm) {
        printf("S3_OP name=%s w=%u h=%u offset=%u pad=%u arm=%u n=%u soak=%u cold=%d p50=%d p95=%d "
               "hash=%08x hits=%u mask=%u blocks=%u expect=%u status=%d exact=%d guard=%d dispatch=%d "
               "wi=%zu wp=%zu complete=%d peak_i=%d peak_p=%d delta_i=%d delta_p=%d stack_free=%u\n",
               t->name, w, h, offset, padding, arm, (unsigned)samples, soak, cold[arm], times[arm][(samples - 1) / 2],
               times[arm][(95 * samples - 1) / 100], (unsigned)(initialized ? checksum(reference, out_size) : 0),
               hits[arm], mask[arm], blocks[arm], expected, (int)status, exact, intact, dispatch,
               mem[arm].workspace_internal_high_water, mem[arm].workspace_psram_high_water, mem[arm].accounting_complete,
               (int)begin_i - (int)low_i, (int)begin_p - (int)low_p, delta_i, delta_p, (unsigned)uxTaskGetStackHighWaterMark(NULL));
    }
    return !status && exact && intact && dispatch;
}

// Verify that the unsupported P4 encoder leaves S3 on the original software contract.
// Decode to GRAY8 first, then measure conversion of the transient decoded image.
static bool codec(uint8_t **storage)
{
    const esp_vision_libs_transform_config_t transform = {
        .x_scale = 1, .y_scale = 1, .black_background = true, .rgb_channel = -1, .alpha = 255,
    };
    enum { W = 160, H = 48, BYTES = W * H };
    const esp_vision_libs_image_view_t image = {storage[0], BYTES, W, H, W, G};
    esp_vision_libs_jpeg_encoder_t encoder = NULL;
    bool ok = esp_vision_libs_jpeg_encoder_create(65536, &encoder) == ESP_VISION_LIBS_UNSUPPORTED &&
              !encoder && esp_vision_libs_jpeg_encoder_destroy(&encoder) == ESP_VISION_LIBS_OK;
    for (unsigned i = 0; i < BYTES; ++i) {
        storage[0][i] = (uint8_t)(i * 37 + 53);
    }
    for (int i = 1; i <= 3; ++i) {
        memset(storage[i], CANARY, LIMIT + 2 * PAD);
    }
    esp_vision_libs_bytes_buffer_t a = {storage[1] + PAD, LIMIT, 0, 0};
    esp_vision_libs_bytes_buffer_t b = {storage[2] + PAD, LIMIT, 0, 0};
    int encode[2][N] = {0};
    for (int i = -WARM; i < N; ++i) {
        a.size_bytes = b.size_bytes = 0;
        int64_t start = esp_timer_get_time();
        int status = esp_vision_libs_jpeg_encode_into(&image, 70, ESP_VISION_LIBS_JPEG_AUTO, &a);
        int64_t mid = esp_timer_get_time();
        int second = esp_vision_libs_jpeg_encoder_encode_into(NULL, &image, 70, ESP_VISION_LIBS_JPEG_AUTO, &b);
        int64_t end = esp_timer_get_time();
        if (status || second || !a.size_bytes || a.size_bytes > LIMIT || a.size_bytes != b.size_bytes ||
                memcmp(a.data, b.data, a.size_bytes)) {
            return false;
        }
        if (i >= 0) {
            encode[0][i] = (int)(mid - start);
            encode[1][i] = (int)(end - mid);
        }
    }
    for (int arm = 0; arm < 2; ++arm) {
        qsort(encode[arm], N, sizeof(int), order);
    }
    printf("S3_JPEG n=%d unsupported=%d legacy50=%d legacy95=%d null50=%d null95=%d size=%zu hash=%08x\n", N, ok,
           encode[0][14], encode[0][28], encode[1][14], encode[1][28], a.size_bytes, (unsigned)checksum(a.data, a.size_bytes));
    const esp_vision_libs_bytes_view_t view = {a.data, a.size_bytes};
    for (unsigned offset = 0; offset <= 2; offset += 2) {
        memset(storage[3], CANARY, LIMIT + 2 * PAD);
        esp_vision_libs_image_buffer_t dst = {storage[3] + PAD + offset, BYTES * 2, W, H, W * 2, R};
        int times[ARMS][N] = {0};
        unsigned count[ARMS] = {0};
        for (int i = -WARM; i < N; ++i) {
            for (int j = 0; j < ARMS; ++j) {
                int arm = (j + i + WARM) % ARMS;
                memset(dst.data, 0x59, BYTES * 2);
#ifdef VISION_S3_TRACE
                evtest_reset(arm);
#endif
                int64_t start = esp_timer_get_time();
                if (esp_vision_libs_image_transform_encoded(view, G, NULL, &transform, &dst)) {
                    return false;
                }
                int elapsed = (int)(esp_timer_get_time() - start);
                if (i >= 0) {
                    times[arm][i] = elapsed;
#ifdef VISION_S3_TRACE
                    // The allocator need only provide alignof(max_align_t).
                    ok &= !evtest_mask() || (arm && !offset && evtest_mask() == FLAG(12) && evtest_hits() == H);
                    count[arm] += evtest_hits();
#endif
                }
                if (i == -WARM && !j) {
                    memcpy(storage[4], dst.data, BYTES * 2);
                }
                ok &= !memcmp(storage[4], dst.data, BYTES * 2) && !memcmp(a.data, b.data, a.size_bytes) &&
                      guard(dst.data, BYTES * 2) && guard(a.data, LIMIT) && guard(b.data, LIMIT);
            }
            vTaskDelay(1);
        }
        for (unsigned arm = 0; arm < ARMS; ++arm) {
            qsort(times[arm], N, sizeof(int), order);
            printf("S3_DECODE offset=%u arm=%u n=%d p50=%d p95=%d convert_rows=%u ok=%d hash=%08x\n",
                   offset, arm, N, times[arm][14], times[arm][28], count[arm], ok,
                   (unsigned)checksum(storage[4], BYTES * 2));
        }
    }
    return ok;
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(5000));
    printf("S3_AB_START mode=%s core=%d mhz=%u psram=%u elf=", MODE, xPortGetCoreID(),
           CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, CONFIG_SPIRAM_SPEED);
    const esp_app_desc_t *desc = esp_app_get_description();
    for (unsigned i = 0; i < sizeof(desc->app_elf_sha256); ++i) {
        printf("%02x", desc->app_elf_sha256[i]);
    }
    puts("");
#ifdef VISION_S3_TRACE
    cp3_admission();
#endif
    uint8_t *storage[6] = {0};
    unsigned failed = 0, count = 0;
    for (int i = 0; i < 6; ++i) {
        storage[i] = heap_caps_aligned_alloc(PAD, LIMIT + 3 * PAD, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!storage[i]) {
            ++failed;
            goto cleanup;
        }
    }
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const test_t *t = &cases[i];
        const bool large = t->op == FILL || t->op == COPY;
        failed += !measure(t, large ? 320 : 160, large ? 240 : 48, 0, 0, 0, storage);
        count++;
        if (t->mask) {
            failed += !measure(t, 160, 48, 2, 0, 0, storage);
            count++;
        }
    }
    static const unsigned widths[] = {7, 159, 160, 319, 320, 321};
    for (unsigned i = 0; i < sizeof(widths) / sizeof(widths[0]); ++i) {
        unsigned w = widths[i];
        const test_t pack = {.name = "pack.edge", .op = PACK, .input = G, .output = BITMAP, .mask = w == 7 ? 0 : FLAG(14)};
        failed += !measure(&pack, w, w == 7 ? 1 : 48, 0, w == 319 ? 17 : 0, 0, storage);
        count++;
    }
    static const test_t stress[] = {
        {"soak.xor", POINT, G, G, FLAG(4), esp_vision_libs_image_xor, 0},
        {"soak.add", POINT, R, R, FLAG(6), esp_vision_libs_image_add, 0},
        {"soak.pack", PACK, G, BITMAP, FLAG(14), NULL, 0},
        {"soak.median", MEDIAN, G, G, FLAG(17), NULL, 50},
        {"soak.erode", ERODE, G, G, E, NULL, 0},
    };
    for (unsigned i = 0; i < sizeof(stress) / sizeof(stress[0]); ++i) {
        failed += !measure(&stress[i], 160, 48, 0, 0, 1000, storage);
        count++;
    }
    failed += !codec(storage);
cleanup:
    for (int i = 0; i < 6; ++i) {
        free(storage[i]);
    }
    bool heap_ok = heap_caps_check_integrity_all(true);
    failed += !heap_ok;
    printf("S3_OP_END count=%u failed=%u heap_ok=%d free_i=%zu free_p=%zu largest_i=%zu largest_p=%zu\n",
           count, failed, heap_ok, available(MALLOC_CAP_INTERNAL), available(MALLOC_CAP_SPIRAM),
           heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
           heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
#ifdef VISION_S3_TRACE
    run_software();
    run_helpers();
#endif
    puts(failed ? "S3_AB_FAIL" : "S3_AB_PASS");
    fflush(stdout);
}
