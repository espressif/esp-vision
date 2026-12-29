/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_cpu.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if CONFIG_FREERTOS_UNICORE
#error "The CP3 admission fixture requires both ESP32-S3 cores"
#endif

#define CHECK(condition) do { if (!(condition)) { \
        printf("VISION_LIBS_S3_CP3_FAIL line=%d %s\n", __LINE__, #condition); abort(); \
    } } while (0)

enum { BLOCK = 16, REGISTERS = 8, WIDTH = 320, HEIGHT = 24, PITCH = 336, SAMPLES = 64 };

typedef void (*vector_fn)(const uint8_t *left, const uint8_t *right, uint8_t *out, size_t bytes);
void evl_s3_pie_and(const uint8_t *, const uint8_t *, uint8_t *, size_t);
void evl_s3_pie_nand(const uint8_t *, const uint8_t *, uint8_t *, size_t);
void evl_s3_pie_or(const uint8_t *, const uint8_t *, uint8_t *, size_t);
void evl_s3_pie_nor(const uint8_t *, const uint8_t *, uint8_t *, size_t);
void evl_s3_pie_xor(const uint8_t *, const uint8_t *, uint8_t *, size_t);
void evl_s3_pie_xnor(const uint8_t *, const uint8_t *, uint8_t *, size_t);
void evl_xtensa_pie_invert_blocks(const uint8_t *, uint8_t *, size_t);
void evl_s3_threshold_gray1_blocks(const uint8_t *, uint8_t *, size_t, const uint32_t[8], unsigned);
void evl_s3_gray_rgb565_blocks(const uint8_t *, uint8_t *, uint32_t);
void evl_s3_rgb565_gray_blocks(const uint8_t *, uint8_t *, uint32_t);
void evl_s3_yuv422_gray_blocks(const uint8_t *, uint8_t *, uint32_t);
void evl_s3_rgb565_add(const uint8_t *, const uint8_t *, uint8_t *, size_t);
void evl_s3_rgb565_sub(const uint8_t *, const uint8_t *, uint8_t *, size_t);
void evl_s3_rgb565_rsub(const uint8_t *, const uint8_t *, uint8_t *, size_t);
void evl_s3_rgb565_min(const uint8_t *, const uint8_t *, uint8_t *, size_t);
void evl_s3_rgb565_max(const uint8_t *, const uint8_t *, uint8_t *, size_t);
void evl_s3_rgb565_difference(const uint8_t *, const uint8_t *, uint8_t *, size_t);
void evl_s3_gray3_erode_blocks(const uint8_t *, const uint8_t *, const uint8_t *, uint8_t *, size_t, uint32_t);
void evl_s3_gray3_dilate_blocks(const uint8_t *, const uint8_t *, const uint8_t *, uint8_t *, size_t, uint32_t);
void evl_s3_gray3_median_blocks(const uint8_t *, const uint8_t *, const uint8_t *, uint8_t *, size_t);
void cp3_clobber(const uint8_t *);
int cp3_roundtrip(const uint8_t *, uint8_t *, TaskHandle_t peer);
void cp3_preempt(TaskHandle_t peer);
void s3_dma_copy_test(void);

typedef struct {
    const char *name;
    vector_fn scalar;
    vector_fn vector;
} operation_t;

#define SCALAR(name, formula) \
    static void scalar_##name(const uint8_t *left, const uint8_t *right, uint8_t *out, size_t bytes) \
    { \
        for (size_t i = 0; i < bytes; ++i) { \
            uint8_t a = left[i], b = right[i]; \
            out[i] = (uint8_t)(formula); \
        } \
    }
SCALAR( and, a  &b)
SCALAR(nand, ~(a  &b))
SCALAR( or, a | b)
SCALAR(nor, ~(a | b))
SCALAR(xor, a ^ b)
SCALAR(xnor, ~(a ^ b))

static void scalar_invert(const uint8_t *left, const uint8_t *right, uint8_t *out, size_t bytes)
{
    (void)right;
    for (size_t i = 0; i < bytes; ++i) {
        out[i] = ~left[i];
    }
}

static void vector_invert(const uint8_t *left, const uint8_t *right, uint8_t *out, size_t bytes)
{
    (void)right;
    evl_xtensa_pie_invert_blocks(left, out, bytes);
}

static const operation_t operations[] = {
    {"AND", scalar_and, evl_s3_pie_and}, {"NAND", scalar_nand, evl_s3_pie_nand},
    {"OR", scalar_or, evl_s3_pie_or}, {"NOR", scalar_nor, evl_s3_pie_nor},
    {"XOR", scalar_xor, evl_s3_pie_xor}, {"XNOR", scalar_xnor, evl_s3_pie_xnor},
    {"INVERT", scalar_invert, vector_invert},
};
static _Alignas(BLOCK) uint8_t left[PITCH * HEIGHT + BLOCK], right[sizeof(left)];
static _Alignas(BLOCK) uint8_t output[sizeof(left)], expected[sizeof(left)];

static size_t run_row(const operation_t *op, const uint8_t *a, const uint8_t *b, uint8_t *dst,
                      size_t bytes, bool use_pie)
{
    const uintptr_t addresses = (uintptr_t)a | (uintptr_t)b | (uintptr_t)dst;
    const size_t vector_bytes = use_pie && !(addresses % BLOCK) ? bytes - bytes % BLOCK : 0;
    if (vector_bytes) {
        op->vector(a, b, dst, vector_bytes);
    }
    if (vector_bytes < bytes) {
        op->scalar(a + vector_bytes, b + vector_bytes, dst + vector_bytes, bytes - vector_bytes);
    }
    return vector_bytes;
}

static void input(uint8_t *a, uint8_t *b, size_t bytes)
{
    uint32_t seed = 0x9142db62;
    for (size_t i = 0; i < bytes; ++i) {
        seed = seed * 1664525U + 1013904223U;
        a[i] = (uint8_t)(seed >> 24);
        b[i] = (uint8_t)(seed >> 16);
    }
}

static void layouts(const operation_t *op)
{
    const struct {
        size_t width, pitch, offset;
        unsigned alias;
        size_t vector_bytes;
    } cases[] = {
        {320, 320, 0, 0, 320 * HEIGHT},       /* aligned, disjoint */
        {319, 336, 0, 1, 304 * HEIGHT},       /* odd tail, padded, out aliases left */
        {319, 336, 0, 2, 304 * HEIGHT},       /* out aliases right */
        {319, 319, 0, 0, 304 * 2},            /* packed odd stride: only rows 0 and 16 align */
        {319, 336, 1, 0, 0},                 /* misaligned source falls back */
        {15, 32, 0, 0, 0},                   /* shorter than one register */
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        input(left, right, sizeof(left));
        memset(output, 0xa5, sizeof(output));
        uint8_t *dst = cases[i].alias == 1 ? left : cases[i].alias == 2 ? right : output;
        memcpy(expected, dst, sizeof(expected));
        size_t vector_bytes = 0;
        for (size_t y = 0; y < HEIGHT; ++y) {
            size_t row = y * cases[i].pitch;
            const uint8_t *a = left + row + cases[i].offset;
            const uint8_t *b = right + row;
            op->scalar(a, b, expected + row, cases[i].width);
            vector_bytes += run_row(op, a, b, dst + row, cases[i].width, true);
        }
        CHECK(vector_bytes == cases[i].vector_bytes);
        CHECK(memcmp(dst, expected, sizeof(expected)) == 0);
    }
}

static int order_cycles(const void *a, const void *b)
{
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static void benchmark(const operation_t *op)
{
    uint32_t cycles[2][SAMPLES];
    input(left, right, sizeof(left));
    for (unsigned sample = 0; sample < SAMPLES + 4; ++sample) {
        for (unsigned phase = 0; phase < 2; ++phase) {
            const bool use_pie = (sample + phase) % 2;
            const uint32_t start = esp_cpu_get_cycle_count();
            __asm__ volatile("" ::: "memory");
            size_t vector_bytes = 0;
            for (size_t y = 0; y < HEIGHT; ++y) {
                const size_t row = y * WIDTH;
                vector_bytes += run_row(op, left + row, right + row, output + row, WIDTH, use_pie);
            }
            __asm__ volatile("" ::: "memory");
            const uint32_t elapsed = esp_cpu_get_cycle_count() - start;
            CHECK(vector_bytes == (use_pie ? WIDTH * HEIGHT : 0));
            if (sample >= 4) {
                cycles[use_pie][sample - 4] = elapsed;
            }
        }
    }
    for (unsigned backend = 0; backend < 2; ++backend) {
        qsort(cycles[backend], SAMPLES, sizeof(cycles[backend][0]), order_cycles);
        printf("CP3_BENCH op=%s backend=%s width=%d height=%d n=%d p50_cycles=%lu p95_cycles=%lu workspace=0\n",
               op->name, backend ? "pie" : "scalar", WIDTH, HEIGHT, SAMPLES,
               (unsigned long)cycles[backend][SAMPLES / 2 - 1],
               (unsigned long)cycles[backend][(SAMPLES * 95 + 99) / 100 - 1]);
    }
}

static void pixel_layouts(void)
{
    _Alignas(BLOCK) uint8_t gray[256], bitmap[36], wanted[sizeof(bitmap)], rgb[512];
    for (size_t i = 0; i < sizeof(gray); ++i) {
        gray[i] = i;
    }
    _Alignas(BLOCK) uint8_t luma_check[sizeof(gray) + BLOCK];
    memset(luma_check, 0xa5, sizeof(luma_check));
    for (size_t i = 0; i < sizeof(gray); ++i) {
        rgb[2 * i] = gray[i];
        rgb[2 * i + 1] = 255 - gray[i];
    }
    evl_s3_yuv422_gray_blocks(rgb, luma_check, sizeof(gray));
    CHECK(!memcmp(luma_check, gray, sizeof(gray)));
    for (size_t i = sizeof(gray); i < sizeof(luma_check); ++i) {
        CHECK(luma_check[i] == 0xa5);
    }
    evl_s3_gray_rgb565_blocks(gray, rgb, sizeof(gray));
    for (size_t i = 0; i < sizeof(gray); ++i) {
        const unsigned v = gray[i];
        const unsigned pixel = ((v & 248) << 8) | ((v & 252) << 3) | (v >> 3);
        CHECK(rgb[i * 2] == (pixel & 255) && rgb[i * 2 + 1] == (pixel >> 8));
    }
    const uint8_t intervals[][2] = {{0, 0}, {255, 255}, {0, 255}, {127, 128}, {33, 170}, {8, 15}};
    for (size_t r = 0; r < sizeof(intervals) / sizeof(intervals[0]); ++r) {
        const unsigned low = intervals[r][0], high = intervals[r][1];
        _Alignas(BLOCK) uint32_t bounds[8];
        for (size_t i = 0; i < 4; ++i) {
            bounds[i] = (low ^ 128U) * UINT32_C(0x01010101);
            bounds[4 + i] = (high ^ 128U) * UINT32_C(0x01010101);
        }
        for (unsigned invert = 0; invert < 2; ++invert) {
            memset(bitmap, 0xa5, sizeof(bitmap));
            memcpy(wanted, bitmap, sizeof(wanted));
            memset(wanted + 1, 0, sizeof(gray) / 8);
            for (size_t i = 0; i < sizeof(gray); ++i) {
                wanted[1 + i / 8] |= ((gray[i] >= low && gray[i] <= high) != invert) << (i % 8);
            }
            evl_s3_threshold_gray1_blocks(gray, bitmap + 1, sizeof(gray), bounds, invert ? 0 : UINT16_MAX);
            CHECK(memcmp(bitmap, wanted, sizeof(bitmap)) == 0);
            _Alignas(BLOCK) uint8_t compact[sizeof(gray)];
            memcpy(compact, gray, sizeof(compact));
            evl_s3_threshold_gray1_blocks(compact, compact, sizeof(compact), bounds, invert ? 0 : UINT16_MAX);
            CHECK(memcmp(compact, wanted + 1, sizeof(gray) / 8) == 0);
            CHECK(memcmp(compact + sizeof(gray) / 8, gray + sizeof(gray) / 8, sizeof(gray) * 7 / 8) == 0);
        }
    }
    _Alignas(BLOCK) uint16_t packed[256];
    _Alignas(BLOCK) uint8_t luma[256];
    for (unsigned first = 0; first < 65536; first += 256) {
        for (unsigned i = 0; i < 256; ++i) {
            packed[i] = first + i;
        }
        evl_s3_rgb565_gray_blocks((const uint8_t *)packed, luma, 256);
        for (unsigned i = 0; i < 256; ++i) {
            const unsigned pixel = packed[i];
            unsigned r = pixel >> 11, g = (pixel >> 5) & 63, b = pixel & 31;
            r = (r << 3) | (r >> 2);
            g = (g << 2) | (g >> 4);
            b = (b << 3) | (b >> 2);
            CHECK(luma[i] == (38 * r + 75 * g + 15 * b) >> 7);
        }
    }
    puts("CP3_PIXEL_LAYOUTS gray_values=256 rgb565_values=65536 intervals=6 inverse=2 exact_alias=pass");
}

static unsigned rgb565_reference(unsigned op, unsigned a, unsigned b, unsigned limit)
{
    switch (op) {
    case 0: return a + b > limit ? limit : a + b;
    case 1: return a > b ? a - b : 0;
    case 2: return b > a ? b - a : 0;
    case 3: return a < b ? a : b;
    case 4: return a > b ? a : b;
    default: return a > b ? a - b : b - a;
    }
}

static void rgb565_layouts(void)
{
    static vector_fn const kernels[] = {
        evl_s3_rgb565_add, evl_s3_rgb565_sub, evl_s3_rgb565_rsub,
        evl_s3_rgb565_min, evl_s3_rgb565_max, evl_s3_rgb565_difference,
    };
    _Alignas(BLOCK) uint16_t a[64], b[64], out[64];
    for (unsigned op = 0; op < sizeof(kernels) / sizeof(kernels[0]); ++op) {
        for (unsigned alias = 0; alias < 3; ++alias) {
            uint16_t wanted[sizeof(a) / sizeof(a[0])];
            for (size_t i = 0; i < sizeof(a) / sizeof(a[0]); ++i) {
                a[i] = i * 1037U;
                b[i] = ~a[i];
                wanted[i] = rgb565_reference(op, a[i] >> 11, b[i] >> 11, 31) << 11 |
                            rgb565_reference(op, (a[i] >> 5) & 63, (b[i] >> 5) & 63, 63) << 5 |
                            rgb565_reference(op, a[i] & 31, b[i] & 31, 31);
            }
            uint16_t *dst = alias == 1 ? a : alias == 2 ? b : out;
            kernels[op]((const uint8_t *)a, (const uint8_t *)b, (uint8_t *)dst, sizeof(a));
            CHECK(memcmp(dst, wanted, sizeof(wanted)) == 0);
        }
    }
    puts("CP3_RGB565_LAYOUTS operations=6 vector_pixels=64 alias_cases=3");
}

static void morphology_layouts(void)
{
    _Alignas(BLOCK) uint8_t rows[3][64], out[64], wanted[64];
    uint32_t seed = 30247;
    for (size_t y = 0; y < 3; ++y) {
        for (size_t x = 0; x < sizeof(out); ++x) {
            seed = seed * 1664525U + 1013904223U;
            rows[y][x] = seed & 128 ? (uint8_t)(seed >> 24) : 0;
        }
    }
    for (int limit = 0; limit <= 9; ++limit) {
        for (unsigned erode = 0; erode <= 1; ++erode) {
            memset(out, 0xa5, sizeof(out));
            memcpy(wanted, out, sizeof(out));
            for (size_t x = 16; x < 48; ++x) {
                int count = 0;
                for (size_t y = 0; y < 3; ++y) {
                    count += (rows[y][x - 1] != 0) + (rows[y][x] != 0) + (rows[y][x + 1] != 0);
                }
                if (erode) {
                    wanted[x] = count < 9 - limit ? 0 : rows[1][x];
                } else {
                    wanted[x] = count > limit ? 255 : rows[1][x];
                }
            }
            const uint32_t bound = (uint8_t)(erode ? -limit : limit - 9) * UINT32_C(0x01010101);
            if (erode) {
                evl_s3_gray3_erode_blocks(rows[0], rows[1], rows[2], out + 16, 2, bound);
            } else {
                evl_s3_gray3_dilate_blocks(rows[0], rows[1], rows[2], out + 16, 2, bound);
            }
            CHECK(memcmp(out, wanted, sizeof(out)) == 0);
        }
    }
    puts("CP3_MORPH_LAYOUTS operations=2 thresholds=10 vector_pixels=32");
}

static void median_layouts(void)
{
    _Alignas(BLOCK) uint8_t rows[3][64], out[64], wanted[64];
    uint32_t seed = 46177;
    for (unsigned sample = 0; sample < 100; ++sample) {
        for (size_t y = 0; y < 3; ++y) {
            for (size_t x = 0; x < 64; ++x) {
                seed = seed * 1664525U + 1013904223U;
                rows[y][x] = seed >> 24;
            }
        }
        memset(out, 0xa5, sizeof(out));
        memcpy(wanted, out, sizeof(out));
        for (size_t x = 16; x < 48; ++x) {
            uint8_t sorted[9];
            size_t count = 0;
            for (size_t y = 0; y < 3; ++y) {
                for (size_t k = x - 1; k <= x + 1; ++k) {
                    const uint8_t value = rows[y][k];
                    size_t index = count++;
                    for (; index && sorted[index - 1] > value; --index) {
                        sorted[index] = sorted[index - 1];
                    }
                    sorted[index] = value;
                }
            }
            wanted[x] = sorted[3] & 0xfc;
        }
        evl_s3_gray3_median_blocks(rows[0], rows[1], rows[2], out + 16, 2);
        CHECK(memcmp(out, wanted, sizeof(out)) == 0);
    }
    puts("CP3_MEDIAN_LAYOUTS rank=4 windows=3200");
}

static const _Alignas(BLOCK) uint8_t peer_sentinels[BLOCK * REGISTERS] = {
    [0] = 0xfe, [16] = 0xfd, [32] = 0xfc, [48] = 0xfb,
    [64] = 0xfa, [80] = 0xf9, [96] = 0xf8, [112] = 0xf7,
};

void cp3_preempt(TaskHandle_t peer)
{
    xTaskNotifyGive(peer);
    CHECK(ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000)) == 1);
}

static void competing_task(void *arg)
{
    TaskHandle_t owner = arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        CHECK(xPortGetCoreID() == xTaskGetCoreID(owner));
        cp3_clobber(peer_sentinels);
        xTaskNotifyGive(owner);
    }
}

static void pinned_task(void *arg)
{
    const TaskHandle_t coordinator = arg;
    const int core = xPortGetCoreID();
    TaskHandle_t peer;
    CHECK(xTaskGetCoreID(NULL) == core);
    CHECK(xTaskCreatePinnedToCore(competing_task, "cp3-peer", 4096, xTaskGetCurrentTaskHandle(),
                                  uxTaskPriorityGet(NULL) + 1, &peer, core) == pdPASS);
    _Alignas(BLOCK) uint8_t sentinels[BLOCK * REGISTERS], observed[sizeof(sentinels)];
    for (unsigned repeat = 0; repeat < 128; ++repeat) {
        for (size_t i = 0; i < sizeof(sentinels); ++i) {
            sentinels[i] = (uint8_t)(i * 11U + repeat);
        }
        CHECK(cp3_roundtrip(sentinels, observed, peer) == 13);
        CHECK(memcmp(sentinels, observed, sizeof(sentinels)) == 0);
    }
    vTaskDelete(peer);
    printf("CP3_CONTEXT core=%d preemptions=128 q_registers=%d sar_byte=pass\n", core, REGISTERS);
    if (core == 0) {
        pixel_layouts();
        rgb565_layouts();
        morphology_layouts();
        median_layouts();
        for (size_t i = 0; i < sizeof(operations) / sizeof(operations[0]); ++i) {
            layouts(&operations[i]);
            benchmark(&operations[i]);
        }
    }
    xTaskNotifyGive(coordinator);
    vTaskDelete(NULL);
}

static void unpinned_task(void *arg)
{
    const TaskHandle_t coordinator = arg;
    const int before = xTaskGetCoreID(NULL);
    CHECK(before == tskNO_AFFINITY);
    cp3_clobber(peer_sentinels);
    const int core = xPortGetCoreID();
    const int after = xTaskGetCoreID(NULL);
    CHECK(after == core);
    printf("CP3_AFFINITY before=%d after=%d executing_core=%d\n", before, after, core);
    xTaskNotifyGive(coordinator);
    vTaskDelete(NULL);
}

void app_main(void)
{
    /* Give the USB CDC host time to reopen the port after the ROM reset. */
    vTaskDelay(pdMS_TO_TICKS(3000));
    puts("VISION_LIBS_S3_CP3_START");
    TaskHandle_t coordinator = xTaskGetCurrentTaskHandle();
    CHECK(xTaskCreate(unpinned_task, "cp3-affinity", 4096, coordinator, 3, NULL) == pdPASS);
    CHECK(ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(8000)) == 1);
    for (int core = 0; core < 2; ++core) {
        CHECK(xTaskCreatePinnedToCore(pinned_task, "cp3-owner", 4096, coordinator, 3, NULL, core) == pdPASS);
        CHECK(ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(8000)) == 1);
    }
    s3_dma_copy_test();
    puts("VISION_LIBS_S3_CP3_PASS");
}
