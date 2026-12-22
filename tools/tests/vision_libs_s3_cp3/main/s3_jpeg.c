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

void evtest_reset(int enable);
unsigned evtest_hits(void);
unsigned evtest_mask(void);
unsigned evtest_blocks(void);

enum { W = 160, H = 48, LIMIT = 32768, PAD = 64, N = 30, WARM = 3, POISON = 0xa7 };
static unsigned software;
static esp_vision_libs_status_t backend_status;

#define JPEG_ARGS const esp_vision_libs_image_view_t *image, int quality, \
    esp_vision_libs_subsampling_t sampling, esp_vision_libs_bytes_buffer_t *out
esp_vision_libs_status_t __real_evl_imlib_jpeg_encode_into(JPEG_ARGS);
esp_vision_libs_status_t __wrap_evl_imlib_jpeg_encode_into(JPEG_ARGS)
{
    backend_status = __real_evl_imlib_jpeg_encode_into(image, quality, sampling, out);
    ++software;
    return backend_status;
}

static esp_vision_libs_status_t encode(bool handle, const esp_vision_libs_image_view_t *src, int quality,
                                       esp_vision_libs_bytes_buffer_t *out)
{
    if (handle) {
        return esp_vision_libs_jpeg_encoder_encode_into(NULL, src, quality, ESP_VISION_LIBS_JPEG_AUTO, out);
    }
    return esp_vision_libs_jpeg_encode_into(src, quality, ESP_VISION_LIBS_JPEG_AUTO, out);
}

static void reset(int arm)
{
    evtest_reset(arm);
    software = 0;
    backend_status = ESP_VISION_LIBS_BACKEND_ERROR;
}

static bool no_cp3(void)
{
    return !evtest_hits() && !evtest_mask() && !evtest_blocks();
}

static int compare(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static bool unchanged(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        if (p[i] != POISON) {
            return false;
        }
    }
    return true;
}

static bool guarded(const uint8_t *p, size_t n)
{
    return unchanged(p - PAD, PAD) && unchanged(p + n, PAD);
}

static bool intact(const esp_vision_libs_image_view_t *src)
{
    const uint8_t *p = src->data;
    for (size_t i = 0; i < src->size_bytes; ++i) {
        if (p[i] != (uint8_t)(37 * i + 53)) {
            return false;
        }
    }
    return guarded(p, src->size_bytes);
}

static uint32_t hash_bytes(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261U;
    for (size_t i = 0; i < n; ++i) {
        h = (h ^ p[i]) * 16777619U;
    }
    return h;
}

static bool errors(bool handle, int arm, const char *name, const char *format,
                   const esp_vision_libs_image_view_t *src, uint8_t *dst, size_t encoded)
{
    const size_t sizes[] = {1, 64, encoded - 1, 0, LIMIT};
    bool exact = true, guard = true, dispatch = true;
    unsigned calls = 0, hits = 0, mask = 0, blocks = 0;
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        // The contract permits partial writes within a short output buffer.
        const size_t capacity = sizes[i];
        const bool invalid = capacity == LIMIT;
        const unsigned expected_calls = capacity && !invalid;
        const esp_vision_libs_status_t expected_status = invalid ?
                                                         ESP_VISION_LIBS_INVALID_ARGUMENT : ESP_VISION_LIBS_BUFFER_TOO_SMALL;
        memset(dst - PAD, POISON, LIMIT + 2 * PAD);
        esp_vision_libs_bytes_buffer_t out = {capacity ? dst : NULL, capacity, 37, 53};
        reset(arm);
        const esp_vision_libs_status_t status = encode(handle, src, invalid ? 0 : 70, &out);
        calls += software;
        hits += evtest_hits();
        mask |= evtest_mask();
        blocks += evtest_blocks();
        dispatch &= no_cp3() && software == expected_calls && (!software || backend_status == expected_status);
        exact &= status == expected_status && out.data == (capacity ? dst : NULL) && out.capacity_bytes == capacity &&
                 out.size_bytes == (invalid ? 37 : 0) && out.required_bytes == (invalid ? 53 : 0);
        const size_t writable = invalid ? 0 : capacity;
        guard &= intact(src) && unchanged(dst - PAD, PAD) && unchanged(dst + writable, LIMIT + PAD - writable);
    }
    printf("S3_JPEG_ERROR_CASES name=%s fmt=%s arm=%d short=3 zero=1 invalid=1 sw=%u hits=%u mask=%u "
           "blocks=%u exact=%d guard=%d dispatch=%d\n",
           name, format, arm, calls, hits, mask, blocks, exact, guard, dispatch);
    return exact && guard && dispatch;
}

static bool measure(bool rgb, uint8_t **data)
{
    const size_t pitch = W * (rgb ? 2 : 1);
    const char *format = rgb ? "rgb565" : "gray8";
    uint8_t *input = data[0] + PAD;
    uint8_t *reference = data[1];
    // Byte-aligned output is valid for both public entry points.
    uint8_t *output = data[2] + PAD + 1;
    memset(data[0], POISON, pitch * H + 2 * PAD);
    for (size_t i = 0; i < pitch * H; ++i) {
        input[i] = (uint8_t)(37 * i + 53);
    }
    const esp_vision_libs_image_view_t src = {
        input, pitch * H, W, H, pitch, rgb ? ESP_VISION_LIBS_RGB565_LE : ESP_VISION_LIBS_GRAY8
    };
    size_t encoded = 0;
    bool ok = true;
    for (int handle = 0; handle < 2; ++handle) {
        const char *name = handle ? "jpeg_encoder_encode_into" : "jpeg_encode_into";
        int us[2][N];
        unsigned calls[2] = {0}, hits[2] = {0}, masks[2] = {0}, blocks[2] = {0};
        bool exact = true, guard = true, dispatch = true;
        for (int i = -WARM; i < N; ++i) {
            for (int j = 0; j < 2; ++j) {
                int arm = (i + WARM + j) % 2;
                memset(output - PAD, POISON, LIMIT + 2 * PAD);
                esp_vision_libs_bytes_buffer_t out = {output, LIMIT, 37, 53};
                reset(arm);
                int64_t start = esp_timer_get_time();
                const esp_vision_libs_status_t status = encode(handle, &src, 70, &out);
                int elapsed = (int)(esp_timer_get_time() - start);
                dispatch &= no_cp3() && software == 1 && backend_status == ESP_VISION_LIBS_OK;
                if (i >= 0) {
                    us[arm][i] = elapsed;
                    calls[arm] += software;
                    hits[arm] += evtest_hits();
                    masks[arm] |= evtest_mask();
                    blocks[arm] += evtest_blocks();
                }
                if (status || out.data != output || out.capacity_bytes != LIMIT ||
                        out.size_bytes <= 64 || out.size_bytes > LIMIT || out.required_bytes != out.size_bytes) {
                    return false;
                }
                if (!encoded) {
                    encoded = out.size_bytes;
                    memcpy(reference, output, encoded);
                    if (!esp_vision_libs_jpeg_validate(reference, encoded, W, H)) {
                        return false;
                    }
                }
                exact &= out.size_bytes == encoded && !memcmp(output, reference, encoded);
                guard &= intact(&src) && guarded(output, LIMIT);
            }
            vTaskDelay(2);
        }
        for (int arm = 0; arm < 2; ++arm) {
            qsort(us[arm], N, sizeof(int), compare);
            printf("S3_JPEG_API name=%s fmt=%s arm=%d w=%d h=%d n=%d p50=%d p95=%d size=%zu hash=%08x "
                   "sw=%u hits=%u mask=%u blocks=%u exact=%d guard=%d dispatch=%d stack_free=%u\n",
                   name, format, arm, W, H, N, us[arm][14], us[arm][28], encoded, (unsigned)hash_bytes(reference, encoded),
                   calls[arm], hits[arm], masks[arm], blocks[arm], exact, guard, dispatch,
                   (unsigned)uxTaskGetStackHighWaterMark(NULL));
            ok &= errors(handle, arm, name, format, &src, output, encoded);
        }
        ok &= exact && guard && dispatch;
    }
    return ok;
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(5000));
    printf("S3_AB_START mode=DJ core=%d mhz=%u psram=%u elf=", xPortGetCoreID(),
           CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, CONFIG_SPIRAM_SPEED);
    const esp_app_desc_t *desc = esp_app_get_description();
    for (unsigned i = 0; i < sizeof(desc->app_elf_sha256); ++i) {
        printf("%02x", desc->app_elf_sha256[i]);
    }
    puts("");
    esp_vision_libs_jpeg_encoder_t encoder = NULL;
    reset(1);
    bool unavailable = esp_vision_libs_jpeg_encoder_create(65536, &encoder) == ESP_VISION_LIBS_UNSUPPORTED && !encoder;
    bool destroyed = esp_vision_libs_jpeg_encoder_destroy(&encoder) == ESP_VISION_LIBS_OK && !encoder;
    printf("S3_JPEG_ENGINE unsupported=%d destroyed=%d sw=%u hits=%u mask=%u blocks=%u\n",
           unavailable, destroyed, software, evtest_hits(), evtest_mask(), evtest_blocks());
    unsigned failed = !unavailable || !destroyed || !no_cp3() || software;
    uint8_t *data[3] = {0};
    for (unsigned i = 0; i < 3; ++i) {
        data[i] = heap_caps_aligned_alloc(PAD, LIMIT + 3 * PAD, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        failed += !data[i];
    }
    if (!failed) {
        failed += !measure(false, data);
        failed += !measure(true, data);
    }
    for (unsigned i = 0; i < 3; ++i) {
        free(data[i]);
    }
    failed += !heap_caps_check_integrity_all(true);
    puts(failed ? "S3_AB_FAIL" : "S3_AB_PASS");
    fflush(stdout);
}
