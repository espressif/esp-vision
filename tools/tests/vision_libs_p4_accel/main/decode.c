/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_vision_libs.h"
#include "../../../../components/esp_vision_libs/src/backends/p4_jpeg/decode_diagnostic.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { printf("ACCEL_FAIL decode=%d %s\n", __LINE__, #expr); abort(); } } while (0)

enum {
    WIDTH = 320,
    HEIGHT = 240,
    PIXELS = WIDTH * HEIGHT,
    GUARD = 128,
    WARMUP = 3,
    SAMPLES = 30,
};

static unsigned submitted;
static unsigned completed;

esp_err_t __real_jpeg_decoder_process(jpeg_decoder_handle_t, const jpeg_decode_cfg_t *, const uint8_t *,
                                      uint32_t, uint8_t *, uint32_t, uint32_t *);

esp_err_t __wrap_jpeg_decoder_process(jpeg_decoder_handle_t decoder, const jpeg_decode_cfg_t *cfg,
                                      const uint8_t *input, uint32_t length, uint8_t *output,
                                      uint32_t capacity, uint32_t *size)
{
    ++submitted;
    esp_err_t err = __real_jpeg_decoder_process(decoder, cfg, input, length, output, capacity, size);
    completed += err == ESP_OK && *size == capacity;
    return err;
}

static uint8_t *allocate(size_t bytes)
{
    uint8_t *storage = heap_caps_aligned_alloc(GUARD, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    CHECK(storage);
    return storage;
}

static void check_fill(const uint8_t *p, size_t bytes)
{
    for (size_t i = 0; i < bytes; ++i) {
        CHECK(p[i] == 0xa5);
    }
}

static int compare_us(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static void compare_pixels(const char *name, bool gray, uint8_t *const outputs[2])
{
    unsigned mismatches = 0;
    unsigned total[3] = {0};
    unsigned peak[3] = {0};
    for (unsigned i = 0; i < PIXELS; ++i) {
        const unsigned a = gray ? outputs[0][i] : ((uint16_t *)outputs[0])[i];
        const unsigned b = gray ? outputs[1][i] : ((uint16_t *)outputs[1])[i];
        mismatches += a != b;
        const unsigned shift[] = {gray ? 0 : 11, 5, 0};
        const unsigned mask[] = {gray ? 255 : 31, 63, 31};
        for (unsigned c = 0; c < (gray ? 1 : 3); ++c) {
            int lhs = (a >> shift[c]) & mask[c];
            int rhs = (b >> shift[c]) & mask[c];
            unsigned delta = abs(lhs - rhs);
            total[c] += delta;
            if (delta > peak[c]) {
                peak[c] = delta;
            }
        }
    }
    // This diagnostic records differences. An inexact output is not a
    // conforming replacement for the public decoder.
    printf("DECODE op=%s mismatch=%u pixels=%u max=%u,%u,%u mae=%.4f,%.4f,%.4f exact=%u\n", name,
           mismatches, PIXELS, peak[0], peak[1], peak[2], (double)total[0] / PIXELS,
           (double)total[1] / PIXELS, (double)total[2] / PIXELS, mismatches == 0);
}

static void decode_pair(const char *name, bool gray, esp_vision_libs_subsampling_t sampling)
{
    const size_t stride = WIDTH * (gray ? 1 : 2);
    const size_t bytes = stride * HEIGHT;
    const esp_vision_libs_pixel_format_t format = gray ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE;
    uint8_t *reference[2] = {allocate(bytes), allocate(bytes)};
    uint8_t *stream = allocate(PIXELS * 2);
    const size_t padded_bytes = bytes + 16 * HEIGHT;
    uint8_t *storage = allocate(padded_bytes + 2 * GUARD);
    uint8_t *pixels = storage + GUARD;
    memset(storage, 0xa5, padded_bytes + 2 * GUARD);
    for (unsigned i = 0; i < PIXELS; ++i) {
        const unsigned x = i % WIDTH;
        const unsigned y = i / WIDTH;
        if (gray) {
            reference[0][i] = (x + 2 * y) >> 2;
        } else {
            ((uint16_t *)reference[0])[i] = ((x * 31 / WIDTH) << 11) | ((y * 63 / HEIGHT) << 5) |
                                            ((x + y) * 31 / (WIDTH + HEIGHT));
        }
    }
    const esp_vision_libs_image_view_t src = {reference[0], bytes, WIDTH, HEIGHT, stride, format};
    esp_vision_libs_bytes_buffer_t encoded = {.data = stream, .capacity_bytes = PIXELS * 2};
    CHECK(esp_vision_libs_jpeg_encode_into(&src, 75, sampling, &encoded) == ESP_VISION_LIBS_OK);
    const esp_vision_libs_bytes_view_t input = {stream, encoded.size_bytes};
    esp_vision_libs_image_buffer_t dst = {pixels, bytes, WIDTH, HEIGHT, stride, format};
    const esp_vision_libs_context_config_t limits = {
        .workspace_psram_bytes = 512 * 1024,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t contexts[2] = {NULL, NULL};
    for (int arm = 0; arm < 2; ++arm) {
        CHECK(esp_vision_libs_context_create(&limits, &contexts[arm]) == ESP_VISION_LIBS_OK);
    }
    const esp_vision_libs_decode_config_t cfg = {.codec = ESP_VISION_LIBS_CODEC_JPEG};
    const jpeg_decode_engine_cfg_t engine_cfg = {.timeout_ms = 200};
    jpeg_decoder_handle_t engine = NULL;
    const int64_t setup = esp_timer_get_time();
    ESP_ERROR_CHECK(jpeg_new_decoder_engine(&engine_cfg, &engine));
    const int setup_us = esp_timer_get_time() - setup;
    unsigned calls_before = submitted;
    esp_vision_libs_image_buffer_t misaligned = dst;
    misaligned.data = pixels + 2;
    CHECK(evl_jpeg_p4_decode_diagnostic(contexts[1], engine, input, &misaligned) == ESP_VISION_LIBS_UNSUPPORTED);
    CHECK(input.size_bytes < bytes);
    memcpy(reference[1] + 1, stream, input.size_bytes);
    const esp_vision_libs_bytes_view_t shifted = {reference[1] + 1, input.size_bytes};
    CHECK(evl_jpeg_p4_decode_diagnostic(contexts[1], engine, shifted, &dst) == ESP_VISION_LIBS_UNSUPPORTED);
    esp_vision_libs_image_buffer_t padded = dst;
    padded.stride_bytes += 16;
    padded.capacity_bytes = padded_bytes;
    CHECK(evl_jpeg_p4_decode_diagnostic(contexts[1], engine, input, &padded) == ESP_VISION_LIBS_UNSUPPORTED);
    // Keep the output DMA span cache-line aligned, but stop short of a
    // complete MCU row. The public decoder can still decode this stream.
    esp_vision_libs_image_view_t partial = src;
    partial.height -= 2;
    partial.size_bytes = partial.height * stride;
    esp_vision_libs_bytes_buffer_t odd = {.data = reference[1], .capacity_bytes = bytes};
    CHECK(esp_vision_libs_jpeg_encode_into(&partial, 75, sampling, &odd) == ESP_VISION_LIBS_OK);
    const esp_vision_libs_bytes_view_t short_frame = {odd.data, odd.size_bytes};
    esp_vision_libs_image_buffer_t tail = dst;
    tail.height = partial.height;
    tail.capacity_bytes = partial.size_bytes;
    CHECK(evl_jpeg_p4_decode_diagnostic(contexts[1], engine, short_frame, &tail) == ESP_VISION_LIBS_UNSUPPORTED);
    check_fill(storage, padded_bytes + 2 * GUARD);
    CHECK(esp_vision_libs_image_decode(contexts[0], short_frame, &cfg, &tail) == ESP_VISION_LIBS_OK);
    check_fill(pixels + partial.size_bytes, padded_bytes - partial.size_bytes + GUARD);
    CHECK(submitted == calls_before);

    int us[2][SAMPLES + WARMUP];
    const unsigned before = completed;
    for (int i = 0; i < WARMUP + SAMPLES; ++i) {
        for (int order = 0; order < 2; ++order) {
            const int hw = (i + order) & 1;
            const unsigned calls = submitted;
            const unsigned previous = completed;
            memset(pixels, 0xa5, bytes);
            const int64_t start = esp_timer_get_time();
            esp_vision_libs_status_t status = hw ?
                                              evl_jpeg_p4_decode_diagnostic(contexts[1], engine, input, &dst) :
                                              esp_vision_libs_image_decode(contexts[0], input, &cfg, &dst);
            us[hw][i] = esp_timer_get_time() - start;
            CHECK(status == ESP_VISION_LIBS_OK && completed == previous + hw && submitted == calls + hw);
            CHECK(dst.data == pixels && dst.width == WIDTH && dst.height == HEIGHT && dst.format == format);
            check_fill(storage, GUARD);
            check_fill(pixels + bytes, padded_bytes - bytes + GUARD);
            if (!i) {
                memcpy(reference[hw], pixels, bytes);
            } else {
                CHECK(!memcmp(reference[hw], pixels, bytes));
            }
        }
        vTaskDelay(1);
    }
    ESP_ERROR_CHECK(jpeg_del_decoder_engine(engine));
    printf("DECODE_DISPATCH op=%s setup_us=%d bytes=%u submitted=%u completed=%u rejected=4 guards=1\n",
           name, setup_us, (unsigned)input.size_bytes, submitted - calls_before, completed - before);
    compare_pixels(name, gray, reference);
    for (int arm = 0; arm < 2; ++arm) {
        esp_vision_libs_memory_info_t memory;
        CHECK(esp_vision_libs_context_get_memory_info(contexts[arm], &memory) == ESP_VISION_LIBS_OK);
        qsort(us[arm] + WARMUP, SAMPLES, sizeof(int), compare_us);
        printf("TIME op=%s path=%s w=%d h=%d cold_us=%d p50_us=%d p95_us=%d workspace_psram=%u\n",
               name, arm ? "private_p4" : "cpu", WIDTH, HEIGHT, us[arm][0], us[arm][WARMUP + (SAMPLES - 1) / 2],
               us[arm][WARMUP + (95 * SAMPLES - 1) / 100], (unsigned)memory.workspace_psram_high_water);
        CHECK(esp_vision_libs_context_destroy(&contexts[arm]) == ESP_VISION_LIBS_OK);
        free(reference[arm]);
    }
    free(storage);
    free(stream);
}

void run_decode(void)
{
    decode_pair("decode_gray", true, ESP_VISION_LIBS_JPEG_AUTO);
    decode_pair("decode_420", false, ESP_VISION_LIBS_JPEG_420);
    decode_pair("decode_422", false, ESP_VISION_LIBS_JPEG_422);
    decode_pair("decode_444", false, ESP_VISION_LIBS_JPEG_444);
}
