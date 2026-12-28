/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_vision_libs.h"
#include "driver/jpeg_decode.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <math.h>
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
static bool force_software;
static bool inject_timeout;
static bool skip_driver;

void *__real_evl_hw_jpeg_decode(esp_vision_libs_context_t, esp_vision_libs_bytes_view_t,
                                const esp_vision_libs_encoded_info_t *);

void *__wrap_evl_hw_jpeg_decode(esp_vision_libs_context_t context, esp_vision_libs_bytes_view_t input,
                                const esp_vision_libs_encoded_info_t *info)
{
    return force_software ? NULL : __real_evl_hw_jpeg_decode(context, input, info);
}

esp_err_t __real_jpeg_decoder_process(jpeg_decoder_handle_t, const jpeg_decode_cfg_t *, const uint8_t *,
                                      uint32_t, uint8_t *, uint32_t, uint32_t *);

esp_err_t __wrap_jpeg_decoder_process(jpeg_decoder_handle_t decoder, const jpeg_decode_cfg_t *cfg,
                                      const uint8_t *input, uint32_t length, uint8_t *output,
                                      uint32_t capacity, uint32_t *size)
{
    ++submitted;
    if (skip_driver) {
        memset(output, 0x37, capacity);
        *size = capacity;
        return ESP_OK;
    }
    if (inject_timeout) {
        memset(output, 0x37, capacity / 2);
        return ESP_ERR_TIMEOUT;
    }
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

static unsigned gradient(unsigned i, bool gray)
{
    const unsigned x = i % WIDTH;
    const unsigned y = i / WIDTH;
    if (gray) {
        return (x + 2 * y) >> 2;
    }
    return ((x * 31 / WIDTH) << 11) | ((y * 63 / HEIGHT) << 5) |
           ((x + y) * 31 / (WIDTH + HEIGHT));
}

static void compare_pixels(const char *name, bool gray, uint8_t *const outputs[2])
{
    unsigned mismatches = 0;
    uint64_t squared_error[2] = {0};
    unsigned total[3] = {0};
    unsigned peak[3] = {0};
    for (unsigned i = 0; i < PIXELS; ++i) {
        const unsigned a = gray ? outputs[0][i] : ((uint16_t *)outputs[0])[i];
        const unsigned b = gray ? outputs[1][i] : ((uint16_t *)outputs[1])[i];
        const unsigned original = gradient(i, gray);
        mismatches += a != b;
        const unsigned shift[] = {gray ? 0 : 11, 5, 0};
        const unsigned mask[] = {gray ? 255 : 31, 63, 31};
        for (unsigned c = 0; c < (gray ? 1 : 3); ++c) {
            int lhs = (a >> shift[c]) & mask[c];
            int rhs = (b >> shift[c]) & mask[c];
            // Match the MicroPython RGB565 metric (5/6/5 expanded by 3/2/3 bits).
            int src = (original >> shift[c]) & mask[c];
            int scale = gray ? 1 : (c == 1 ? 4 : 8);
            int cpu = (src - lhs) * scale;
            int hw = (src - rhs) * scale;
            squared_error[0] += cpu * cpu;
            squared_error[1] += hw * hw;
            unsigned delta = abs(lhs - rhs);
            total[c] += delta;
            if (delta > peak[c]) {
                peak[c] = delta;
            }
        }
    }
    const double peak_energy = 255.0 * 255.0 * PIXELS * (gray ? 1 : 3);
    printf("DECODE_PSNR op=%s cpu_db=%.3f hw_db=%.3f\n", name,
           10 * log10(peak_energy / squared_error[0]), 10 * log10(peak_energy / squared_error[1]));
    // Quantized channel limits for this fixed gradient at quality 75.
    CHECK(peak[0] <= 1 && peak[1] <= 1 && peak[2] <= 1);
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
        if (gray) {
            reference[0][i] = gradient(i, true);
        } else {
            ((uint16_t *)reference[0])[i] = gradient(i, false);
        }
    }
    const esp_vision_libs_image_view_t src = {reference[0], bytes, WIDTH, HEIGHT, stride, format};
    esp_vision_libs_bytes_buffer_t encoded = {.data = stream, .capacity_bytes = PIXELS * 2};
    CHECK(esp_vision_libs_jpeg_encode_into(&src, 75, sampling, &encoded) == ESP_VISION_LIBS_OK);
    const esp_vision_libs_bytes_view_t input = {stream, encoded.size_bytes};
    esp_vision_libs_image_buffer_t dst = {pixels, bytes, WIDTH, HEIGHT, stride, format};
    esp_vision_libs_encoded_info_t info;
    size_t workspace;
    CHECK(esp_vision_libs_image_probe(input, &info) == ESP_VISION_LIBS_OK);
    CHECK(esp_vision_libs_image_decode_workspace(&info, format, &workspace) == ESP_VISION_LIBS_OK);
    const esp_vision_libs_context_config_t limits = {
        .workspace_psram_bytes = workspace,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t contexts[2] = {NULL, NULL};
    for (int arm = 0; arm < 2; ++arm) {
        CHECK(esp_vision_libs_context_create(&limits, &contexts[arm]) == ESP_VISION_LIBS_OK);
    }
    const esp_vision_libs_decode_config_t cfg = {.codec = ESP_VISION_LIBS_CODEC_JPEG};
    const unsigned calls_before = submitted;
    const esp_vision_libs_bytes_view_t truncated = {stream, encoded.size_bytes - 1};
    CHECK(esp_vision_libs_image_decode(contexts[1], truncated, &cfg, &dst) != ESP_VISION_LIBS_OK);
    check_fill(storage, padded_bytes + 2 * GUARD);

    // The last MCU row is incomplete. The public decoder must use software.
    esp_vision_libs_image_view_t partial = src;
    partial.height -= 2;
    partial.size_bytes = partial.height * stride;
    esp_vision_libs_bytes_buffer_t odd = {.data = reference[1], .capacity_bytes = bytes};
    CHECK(esp_vision_libs_jpeg_encode_into(&partial, 75, sampling, &odd) == ESP_VISION_LIBS_OK);
    const esp_vision_libs_bytes_view_t short_frame = {odd.data, odd.size_bytes};
    esp_vision_libs_image_buffer_t tail = dst;
    tail.height = partial.height;
    tail.capacity_bytes = partial.size_bytes;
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
            force_software = !hw;
            const int64_t start = esp_timer_get_time();
            esp_vision_libs_status_t status = esp_vision_libs_image_decode(contexts[hw], input, &cfg, &dst);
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
    force_software = false;
    printf("DECODE_DISPATCH op=%s bytes=%u submitted=%u completed=%u guards=1\n",
           name, (unsigned)input.size_bytes, submitted - calls_before, completed - before);
    compare_pixels(name, gray, reference);

#ifdef VISION_HW_JPEG_DECODE
    // Repeated engine creation and teardown must not leave live DMA buffers.
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA;
    const unsigned start_count = completed;
    const size_t free_before = heap_caps_get_free_size(caps);
    for (int i = 0; i < 1000; ++i) {
        CHECK(esp_vision_libs_image_decode(contexts[1], input, &cfg, &dst) == ESP_VISION_LIBS_OK);
        CHECK(!memcmp(pixels, reference[1], bytes));
        if (i % 32 == 0) {
            vTaskDelay(1);
        }
    }
    CHECK(completed == start_count + 1000 && heap_caps_check_integrity_all(true));
    printf("DECODE_SOAK op=%s completed=%u dma_free_before=%u dma_free_after=%u\n",
           name, completed - start_count, (unsigned)free_before, (unsigned)heap_caps_get_free_size(caps));
#endif

    if (!gray) {
        // A successful byte count alone cannot prove full-range conversion.
        const unsigned started = submitted;
        skip_driver = true;
        CHECK(esp_vision_libs_image_decode(contexts[1], input, &cfg, &dst) == ESP_VISION_LIBS_OK);
        skip_driver = false;
        CHECK(submitted == started + 1 && !memcmp(pixels, reference[0], bytes));

        // A separate IDF client still gets IDF's limited-range matrix.
        const jpeg_decode_engine_cfg_t engine_cfg = {.timeout_ms = 200};
        const jpeg_decode_cfg_t stock = {
            .output_format = JPEG_DECODE_OUT_FORMAT_RGB565,
            .rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR,
            .conv_std = JPEG_YUV_RGB_CONV_STD_BT601,
        };
        jpeg_decoder_handle_t engine = NULL;
        uint32_t produced = 0;
        CHECK(jpeg_new_decoder_engine(&engine_cfg, &engine) == ESP_OK);
        CHECK(jpeg_decoder_process(engine, &stock, input.data, input.size_bytes, pixels, bytes, &produced) == ESP_OK);
        CHECK(jpeg_del_decoder_engine(engine) == ESP_OK);
        CHECK(produced == bytes && memcmp(pixels, reference[1], bytes));
        printf("DECODE_RANGE op=%s missed_hook_fallback=1 separate_client=1\n", name);
    }

    // A partial DMA must not consume the scratch needed for a software retry.
    const unsigned previous = submitted;
    inject_timeout = true;
    CHECK(esp_vision_libs_image_decode(contexts[1], input, &cfg, &dst) == ESP_VISION_LIBS_OK);
    inject_timeout = false;
    CHECK(submitted == previous + 1 && !memcmp(pixels, reference[0], bytes));

    // A driver failure followed by software workspace exhaustion must leave
    // the caller buffer unchanged. The smaller context can hold only DMA output.
    esp_vision_libs_context_config_t small = limits;
    small.workspace_psram_bytes = bytes + GUARD;
    esp_vision_libs_context_t limited = NULL;
    CHECK(esp_vision_libs_context_create(&small, &limited) == ESP_VISION_LIBS_OK);
    memset(storage, 0xa5, padded_bytes + 2 * GUARD);
    inject_timeout = true;
    CHECK(esp_vision_libs_image_decode(limited, input, &cfg, &dst) == ESP_VISION_LIBS_NO_MEMORY);
    inject_timeout = false;
    CHECK(submitted == previous + 2);
    check_fill(storage, padded_bytes + 2 * GUARD);
    CHECK(esp_vision_libs_context_destroy(&limited) == ESP_VISION_LIBS_OK);

    // Non-DMA caller storage and row padding must survive the final commit.
    memset(storage, 0xa5, padded_bytes + 2 * GUARD);
    esp_vision_libs_image_buffer_t padded = dst;
    padded.data = pixels + 2;
    padded.stride_bytes += 16;
    padded.capacity_bytes = padded_bytes;
    const unsigned done = completed;
    CHECK(input.size_bytes < PIXELS * 2);
    memmove(stream + 1, stream, input.size_bytes);
    const esp_vision_libs_bytes_view_t shifted = {stream + 1, input.size_bytes};
    CHECK(esp_vision_libs_image_decode(contexts[1], shifted, &cfg, &padded) == ESP_VISION_LIBS_OK);
    CHECK(completed == done + 1);
    check_fill(storage, GUARD + 2);
    for (unsigned y = 0; y < HEIGHT; ++y) {
        uint8_t *row = pixels + 2 + y * padded.stride_bytes;
        CHECK(!memcmp(row, reference[1] + y * stride, stride));
        check_fill(row + stride, 16);
    }
    check_fill(pixels + 2 + padded_bytes, GUARD - 2);
    printf("DECODE_CONTRACT op=%s partial_mcu=1 timeout=1 unchanged=1 shifted=1 padded=1\n", name);
    for (int arm = 0; arm < 2; ++arm) {
        esp_vision_libs_memory_info_t memory;
        CHECK(esp_vision_libs_context_get_memory_info(contexts[arm], &memory) == ESP_VISION_LIBS_OK);
        qsort(us[arm] + WARMUP, SAMPLES, sizeof(int), compare_us);
        printf("TIME op=%s path=%s w=%d h=%d cold_us=%d p50_us=%d p95_us=%d workspace_psram=%u\n",
               name, arm ? CONFIG_IDF_TARGET : "cpu", WIDTH, HEIGHT, us[arm][0], us[arm][WARMUP + (SAMPLES - 1) / 2],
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

#ifdef VISION_HW_JPEG_DECODE
void app_main(void)
{
    run_decode();
    printf("ACCEL_PASS\n");
}
#endif
