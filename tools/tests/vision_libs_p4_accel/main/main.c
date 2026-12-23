/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_vision_libs.h"
#ifdef VISION_P4_DIAGNOSTIC
#include "operators.h"
void run_decode(void);
void run_software(void);
void run_helpers(void);
#endif
#include "driver/ppa.h"
#include "driver/jpeg_encode.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if CONFIG_IDF_TARGET_ESP32S31
#define JPEG_HW_PATH "s31"
#else
#define JPEG_HW_PATH "p4"
#endif

#define CHECK(expr) do { if (!(expr)) { printf("ACCEL_FAIL line=%d %s\n", __LINE__, #expr); abort(); } } while (0)
#define OK(expr) CHECK((expr) == ESP_VISION_LIBS_OK)
enum { SAMPLES = 30, WARMUP = 3, DMA_BYTES = 128 * 1024 };
static esp_vision_libs_context_t context;
static unsigned cpu_encodes;
static bool force_cpu;
static unsigned srm_calls;

// Count actual dispatches, including any automatic software fallback.
esp_vision_libs_status_t __real_evl_imlib_jpeg_encode_into(const esp_vision_libs_image_view_t *, int,
                                                           esp_vision_libs_subsampling_t, esp_vision_libs_bytes_buffer_t *);
esp_vision_libs_status_t __wrap_evl_imlib_jpeg_encode_into(const esp_vision_libs_image_view_t *image, int quality,
                                                           esp_vision_libs_subsampling_t sampling, esp_vision_libs_bytes_buffer_t *out)
{
    ++cpu_encodes;
    return __real_evl_imlib_jpeg_encode_into(image, quality, sampling, out);
}

esp_vision_libs_status_t __real_evl_ppa_try_srm(esp_vision_libs_context_t, const esp_vision_libs_image_view_t *,
                                                const esp_vision_libs_rect_t *, const esp_vision_libs_transform_config_t *,
                                                esp_vision_libs_image_buffer_t *);
esp_vision_libs_status_t __wrap_evl_ppa_try_srm(esp_vision_libs_context_t ctx, const esp_vision_libs_image_view_t *src,
                                                const esp_vision_libs_rect_t *roi, const esp_vision_libs_transform_config_t *cfg,
                                                esp_vision_libs_image_buffer_t *dst)
{
    if (force_cpu) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    esp_vision_libs_status_t status = __real_evl_ppa_try_srm(ctx, src, roi, cfg, dst);
    srm_calls += status == ESP_VISION_LIBS_OK;
    return status;
}

// Inject driver failures only in the contract checks, outside timed calls.
static enum {
    NORMAL,
    TIMEOUT,
    EXCESS,
    TRUNCATED,
    PADDED,
    REENTER,
} fault;
static esp_vision_libs_jpeg_encoder_t active;
static unsigned submissions;

esp_err_t __real_jpeg_encoder_process(jpeg_encoder_handle_t, const jpeg_encode_cfg_t *, const uint8_t *,
                                      uint32_t, uint8_t *, uint32_t, uint32_t *);
esp_err_t __wrap_jpeg_encoder_process(jpeg_encoder_handle_t engine, const jpeg_encode_cfg_t *cfg, const uint8_t *input,
                                      uint32_t bytes, uint8_t *buffer, uint32_t capacity, uint32_t *size)
{
    ++submissions;
    if (fault == TIMEOUT) {
        return ESP_ERR_TIMEOUT;
    }
    if (fault == EXCESS) {
        *size = capacity + 1;
        return ESP_OK;
    }
    if (fault == REENTER) {
        const esp_vision_libs_image_view_t src = {
            input, bytes, cfg->width, cfg->height, cfg->width * 2, ESP_VISION_LIBS_RGB565_LE
        };
        uint8_t byte;
        esp_vision_libs_bytes_buffer_t nested = {.data = &byte, .capacity_bytes = 1, .size_bytes = 1, .required_bytes = 1};
        CHECK(esp_vision_libs_jpeg_encoder_encode_into(active, &src, 40, ESP_VISION_LIBS_JPEG_420, &nested)
              == ESP_VISION_LIBS_BUSY);
        CHECK(!nested.size_bytes && !nested.required_bytes);
        CHECK(esp_vision_libs_jpeg_encoder_destroy(&active) == ESP_VISION_LIBS_BUSY);
    }
    esp_err_t err = __real_jpeg_encoder_process(engine, cfg, input, bytes, buffer, capacity, size);
    if (err == ESP_OK && fault == TRUNCATED) {
        *size /= 2;
    } else if (err == ESP_OK && fault == PADDED) {
        CHECK(*size + 2 <= capacity);
        buffer[(*size)++] = 0xff;
        buffer[(*size)++] = 0;
    }
    return err;
}

static void *allocate(size_t bytes)
{
    void *ptr = heap_caps_aligned_alloc(128, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    CHECK(ptr);
    return ptr;
}

static int compare_us(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static void report(const char *operation, const char *path, int width, int height, int *us)
{
    qsort(us + WARMUP, SAMPLES, sizeof(*us), compare_us);
    printf("TIME op=%s path=%s w=%d h=%d cold_us=%d p50_us=%d p95_us=%d\n", operation, path,
           width, height, us[0], us[WARMUP + (SAMPLES - 1) / 2], us[WARMUP + (95 * SAMPLES - 1) / 100]);
}

static void pattern(uint16_t *data, unsigned width, unsigned height, unsigned variant)
{
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            unsigned tile = ((x / 23 + y / 17 + variant) & 1) * 6;
            unsigned r = (x * 25 / width + tile);
            unsigned g = (y * 50 / height + tile * 2);
            unsigned b = ((x + y) * 24 / (width + height) + variant * 3);
            data[y * width + x] = (r << 11) | (g << 5) | b;
        }
    }
}

static double quality_db(const esp_vision_libs_image_view_t *src, esp_vision_libs_bytes_buffer_t out, uint16_t *decoded)
{
    const esp_vision_libs_decode_config_t cfg = {.codec = ESP_VISION_LIBS_CODEC_JPEG};
    esp_vision_libs_image_buffer_t dst = {decoded, src->size_bytes, src->width, src->height, src->stride_bytes, src->format};
    OK(esp_vision_libs_image_decode(context, (esp_vision_libs_bytes_view_t) {
        out.data, out.size_bytes
    }, &cfg, &dst));
    uint64_t error = 0;
    for (size_t i = 0; i < src->width * src->height; ++i) {
        if (src->format == ESP_VISION_LIBS_GRAY8) {
            int d = ((const uint8_t *)src->data)[i] - ((const uint8_t *)decoded)[i];
            error += d * d * 3;
            continue;
        }
        int a = ((const uint16_t *)src->data)[i], b = decoded[i];
        int r = ((a >> 11) - (b >> 11)) * 8;
        int g = (((a >> 5) & 63) - ((b >> 5) & 63)) * 4;
        int blue = ((a & 31) - (b & 31)) * 8;
        error += r * r + g * g + blue * blue;
    }
    return 10 * log10(255.0 * 255 * 3 * src->width * src->height / error);
}

static void jpeg_contract(esp_vision_libs_jpeg_encoder_t encoder, esp_vision_libs_image_view_t src,
                          esp_vision_libs_bytes_buffer_t out)
{
    active = encoder;
    const unsigned before = submissions;
    out.size_bytes = out.required_bytes = 7;
    CHECK(esp_vision_libs_jpeg_encoder_encode_into(encoder, &src, 0, ESP_VISION_LIBS_JPEG_420, &out)
          == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(out.size_bytes == 7 && out.required_bytes == 7 && submissions == before);
    for (fault = TIMEOUT; fault <= REENTER; ++fault) {
        const unsigned previous = cpu_encodes;
        OK(esp_vision_libs_jpeg_encoder_encode_into(encoder, &src, 40, ESP_VISION_LIBS_JPEG_420, &out));
        CHECK(cpu_encodes == previous + (fault <= TRUNCATED));
        CHECK(out.size_bytes == out.required_bytes);
        CHECK(esp_vision_libs_jpeg_validate(out.data, out.size_bytes, src.width, src.height));
    }
    fault = NORMAL;
    active = NULL;
    const unsigned previous = cpu_encodes;
    OK(esp_vision_libs_jpeg_encoder_encode_into(encoder, &src, 35, ESP_VISION_LIBS_JPEG_AUTO, &out));
    OK(esp_vision_libs_jpeg_encoder_encode_into(encoder, &src, 40, ESP_VISION_LIBS_JPEG_AUTO, &out));
    CHECK(cpu_encodes == previous && submissions == before + 7);
    OK(esp_vision_libs_jpeg_encoder_encode_into(encoder, &src, 60, ESP_VISION_LIBS_JPEG_AUTO, &out));
    CHECK(cpu_encodes == previous + 1 && submissions == before + 7);
}

static void jpeg_heap(const char *name, esp_vision_libs_jpeg_encoder_t encoder, const esp_vision_libs_image_view_t *src,
                      esp_vision_libs_bytes_buffer_t *out)
{
    ESP_ERROR_CHECK(heap_caps_monitor_local_minimum_free_size_start());
    const size_t internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const size_t psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    OK(esp_vision_libs_jpeg_encoder_encode_into(encoder, src, 40, ESP_VISION_LIBS_JPEG_420, out));
    const size_t peak_internal = internal - heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    const size_t peak_psram = psram - heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM);
    ESP_ERROR_CHECK(heap_caps_monitor_local_minimum_free_size_stop());
    printf("HEAP path=%s w=%d peak_internal=%zu peak_psram=%zu\n", name, (int)src->width, peak_internal, peak_psram);
}

static void jpeg_pair(int w, int h)
{
    const size_t bytes = w * h * 2;
    uint16_t *pixels = allocate(bytes + 128), *decoded = allocate(bytes);
    uint8_t *storage = allocate(DMA_BYTES + 128);
    esp_vision_libs_image_view_t src = {pixels, bytes, w, h, w * 2, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_bytes_buffer_t out = {.data = storage + 1, .capacity_bytes = DMA_BYTES};
    esp_vision_libs_jpeg_encoder_t encoder = NULL;
    int us[2][WARMUP + SAMPLES];
    double psnr[2] = {0};
    size_t sizes[2] = {0};
    ESP_ERROR_CHECK(heap_caps_monitor_local_minimum_free_size_start());
    size_t internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    int64_t start = esp_timer_get_time();
    OK(esp_vision_libs_jpeg_encoder_create(DMA_BYTES, &encoder));
    int setup = esp_timer_get_time() - start;
    printf("ENGINE w=%d init_us=%d peak_internal=%zu peak_psram=%zu\n", w, setup,
           internal - heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           psram - heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
    ESP_ERROR_CHECK(heap_caps_monitor_local_minimum_free_size_stop());
    for (unsigned i = 0; i < WARMUP + SAMPLES; ++i) {
        pattern(pixels, w, h, i % 3);
        for (int k = 0; k < 2; ++k) {
            int hw = (i + k) % 2;
            unsigned previous = cpu_encodes;
            start = esp_timer_get_time();
            esp_vision_libs_status_t status = hw ?
                                              esp_vision_libs_jpeg_encoder_encode_into(encoder, &src, 40, ESP_VISION_LIBS_JPEG_420, &out) :
                                              esp_vision_libs_jpeg_encode_into(&src, 40, ESP_VISION_LIBS_JPEG_420, &out);
            us[hw][i] = esp_timer_get_time() - start;
            OK(status);
            CHECK(cpu_encodes == previous + !hw);
            CHECK(out.required_bytes == out.size_bytes && esp_vision_libs_jpeg_validate(out.data, out.size_bytes, w, h));
            double db = quality_db(&src, out, decoded);
            CHECK(db > 20);
            if (i >= WARMUP) {
                psnr[hw] += db;
                sizes[hw] += out.size_bytes;
            }
        }
        vTaskDelay(1);
    }
    for (int hw = 0; hw < 2; ++hw) {
        const char *name = hw ? JPEG_HW_PATH : "imlib";
        jpeg_heap(name, hw ? encoder : NULL, &src, &out);
        report("jpeg", name, w, h, us[hw]);
        printf("JPEG path=%s w=%d decoded=%d bytes=%zu mean_psnr=%.2f\n", name, w, SAMPLES,
               sizes[hw] / SAMPLES, psnr[hw] / SAMPLES);
    }
    jpeg_contract(encoder, src, out);
    out.capacity_bytes = 1;
    CHECK(esp_vision_libs_jpeg_encoder_encode_into(encoder, &src, 40, ESP_VISION_LIBS_JPEG_420, &out)
          == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(!out.size_bytes && !out.required_bytes);
    out.capacity_bytes = DMA_BYTES;
    src.data = pixels + 1;
    pixels[w * h] = 0;
    unsigned previous = cpu_encodes;
    OK(esp_vision_libs_jpeg_encoder_encode_into(encoder, &src, 40, ESP_VISION_LIBS_JPEG_420, &out));
    CHECK(cpu_encodes == previous + 1);
    OK(esp_vision_libs_jpeg_encoder_destroy(&encoder));
    CHECK(!encoder);
    src.data = pixels;
    OK(esp_vision_libs_jpeg_encoder_create(1024, &encoder));
    previous = cpu_encodes;
    OK(esp_vision_libs_jpeg_encoder_encode_into(encoder, &src, 40, ESP_VISION_LIBS_JPEG_420, &out));
    CHECK(cpu_encodes == previous + 1 && esp_vision_libs_jpeg_validate(out.data, out.size_bytes, w, h));
    OK(esp_vision_libs_jpeg_encoder_destroy(&encoder));
    CHECK(heap_caps_check_integrity_all(true));
    printf("CONTRACT w=%d pass\n", w);
    free(storage);
    free(decoded);
    free(pixels);
}

static void jpeg_extra(bool gray)
{
    // Width 248 exercises an odd number of 8-pixel grayscale MCUs.
    const unsigned w = gray ? 248 : 320, h = 240;
    const unsigned stride = gray ? w : 2 * w;
    const size_t bytes = stride * h;
    uint16_t *pixels = allocate(bytes + 128), *decoded = allocate(bytes);
    uint8_t *storage = allocate(DMA_BYTES + 128);
    const esp_vision_libs_image_view_t src = {
        pixels, bytes, w, h, stride, gray ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE
    };
    esp_vision_libs_bytes_buffer_t out = {.data = storage + 1, .capacity_bytes = DMA_BYTES};
    esp_vision_libs_jpeg_encoder_t encoder = NULL;
    OK(esp_vision_libs_jpeg_encoder_create(DMA_BYTES, &encoder));
    int us[2][WARMUP + SAMPLES];
    double quality[2] = {0};
    unsigned count = submissions;
    for (unsigned i = 0; i < WARMUP + SAMPLES; ++i) {
        if (gray) {
            for (unsigned j = 0; j < bytes; ++j) {
                ((uint8_t *)pixels)[j] = (j % w + j / w + i) & 255;
            }
        } else {
            pattern(pixels, w, h, i % 3);
        }
        for (int k = 0; k < 2; ++k) {
            int hw = (i + k) % 2;
            const unsigned previous = cpu_encodes;
            int64_t start = esp_timer_get_time();
            OK(esp_vision_libs_jpeg_encoder_encode_into(hw ? encoder : NULL, &src, gray ? 90 : 50,
                                                        ESP_VISION_LIBS_JPEG_AUTO, &out));
            us[hw][i] = esp_timer_get_time() - start;
            CHECK(cpu_encodes == previous + !hw);
            CHECK(esp_vision_libs_jpeg_validate(out.data, out.size_bytes, w, h));
            double db = quality_db(&src, out, decoded);
            CHECK(db > 20);
            if (i >= WARMUP) {
                quality[hw] += db;
            }
        }
        vTaskDelay(1);
    }
    CHECK(submissions == count + WARMUP + SAMPLES);
    const char *name = gray ? "jpeg_gray" : "jpeg_422";
    printf("QUALITY name=%s ahit=0 bhit=%u a_db=%.2f b_db=%.2f\n", name, submissions - count,
           quality[0] / SAMPLES, quality[1] / SAMPLES);
    report(name, "imlib", w, h, us[0]);
    report(name, JPEG_HW_PATH, w, h, us[1]);
    if (gray) {
#if defined(VISION_P4_DIAGNOSTIC) || CONFIG_IDF_TARGET_ESP32S31
        const size_t internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        const size_t external = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        count = submissions;
        for (unsigned i = 0; i < 1000; ++i) {
            OK(esp_vision_libs_jpeg_encoder_encode_into(encoder, &src, 90, ESP_VISION_LIBS_JPEG_AUTO, &out));
            CHECK(esp_vision_libs_jpeg_validate(out.data, out.size_bytes, w, h));
            if (!(i % 32)) {
                vTaskDelay(1);
            }
        }
        CHECK(submissions == count + 1000);
        printf("SOAK gray=1000 hits=%u internal_delta=%d psram_delta=%d largest_int=%zu largest_psram=%zu stack=%u\n",
               submissions - count, (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL) - (int)internal,
               (int)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) - (int)external,
               heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
               (unsigned)uxTaskGetStackHighWaterMark(NULL));
#endif
        esp_vision_libs_image_view_t odd = src;
        odd.height--;
        count = submissions;
        OK(esp_vision_libs_jpeg_encoder_encode_into(encoder, &odd, 90, ESP_VISION_LIBS_JPEG_AUTO, &out));
        CHECK(submissions == count && esp_vision_libs_jpeg_validate(out.data, out.size_bytes, w, h - 1));
    }
    OK(esp_vision_libs_jpeg_encoder_destroy(&encoder));
    free(storage);
    free(decoded);
    free(pixels);
}

static void draw_pair(int side)
{
    const size_t bytes = side * side * 2;
    uint8_t *indices = allocate(320 * 320);
    uint8_t *canvases[] = {allocate(bytes), allocate(bytes)};
    uint16_t colors[256];
    uint8_t alpha[256];
    for (unsigned i = 0; i < 256; ++i) {
        colors[i] = i * 251;
        alpha[i] = i < 96 ? 0 : i < 208 ? 255 : i;
    }
    for (int i = 0; i < 320 * 320; ++i) {
        indices[i] = (i / 13 + i / 320) & 255;
    }
    const esp_vision_libs_image_view_t image = {indices, 320 * 320, 320, 320, 320, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_operand_t src = {.image = &image};
    esp_vision_libs_transform_config_t cfg = {
        .x_scale = side / 320.f, .y_scale = side / 320.f, .alpha = 255, .rgb_channel = -1,
        .color_palette = colors, .color_palette_count = 256, .alpha_palette = alpha, .alpha_palette_count = 256,
    };
    const esp_vision_libs_point_t at = {0};
    int us[2][WARMUP + SAMPLES];
    size_t scratch[2];
    for (unsigned i = 0; i < WARMUP + SAMPLES; ++i) {
        for (int k = 0; k < 2; ++k) {
            int fast = (i + k) % 2;
            esp_vision_libs_image_buffer_t dst = {canvases[fast], bytes, side, side, side * 2, ESP_VISION_LIBS_RGB565_LE};
            memset(dst.data, 0x37 + i, bytes);
            // No-op for GRAY8 and channel -1, forcing the staged reference.
            cfg.extract_channel_first = !fast;
            OK(esp_vision_libs_draw_image_workspace(&dst, &src, at, NULL, &cfg, &scratch[fast]));
            int64_t start = esp_timer_get_time();
            OK(esp_vision_libs_draw_image(context, &dst, &src, at, NULL, &cfg));
            us[fast][i] = esp_timer_get_time() - start;
        }
        CHECK(!memcmp(canvases[0], canvases[1], bytes));
        vTaskDelay(1);
    }
    CHECK(scratch[0] && !scratch[1]);
    printf("DRAW side=%d reference_workspace=%zu indexed_workspace=%zu\n", side, scratch[0], scratch[1]);
    report("draw", "imlib", side, side, us[0]);
    report("draw", "indexed", side, side, us[1]);
    free(canvases[0]);
    free(canvases[1]);
    free(indices);
}

// Compare an IDF-only scaling experiment with the public nearest-neighbor
// result. Do not route non-unit transforms through PPA based on timing alone.
static void srm_pair(int width, int height, float scale)
{
    const int w = width * scale, h = height * scale;
    const size_t bytes = w * h * 2;
    uint16_t *input = allocate(640 * 640 * 2);
    uint16_t *output[] = {allocate(bytes), allocate(bytes)};
    for (int i = 0; i < 640 * 640; ++i) {
        input[i] = i * 251u + i / 640;
    }
    const esp_vision_libs_image_view_t src = {input, 640 * 640 * 2, 640, 640, 1280, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_rect_t roi = {(640 - width) / 2, (640 - height) / 2, width, height};
    const esp_vision_libs_resize_config_t resize = {.interpolation = ESP_VISION_LIBS_NEAREST};
    const ppa_client_config_t client_cfg = {.oper_type = PPA_OPERATION_SRM, .max_pending_trans_num = 1};
    ppa_client_handle_t client = NULL;
    if (scale != 1) {
        ESP_ERROR_CHECK(ppa_register_client(&client_cfg, &client));
    }
    const ppa_srm_oper_config_t job = {
        .in = {
            .buffer = input, .pic_w = 640, .pic_h = 640, .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
            .block_offset_x = roi.x, .block_offset_y = roi.y, .block_w = width, .block_h = height,
        },
        .out = {.buffer = output[1], .buffer_size = bytes, .pic_w = w, .pic_h = h, .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
        .scale_x = scale, .scale_y = scale, .rotation_angle = PPA_SRM_ROTATION_ANGLE_0, .mode = PPA_TRANS_MODE_BLOCKING,
    };
    int us[2][WARMUP + SAMPLES];
    srm_calls = 0;
    for (unsigned i = 0; i < WARMUP + SAMPLES; ++i) {
        for (int k = 0; k < 2; ++k) {
            int hw = (i + k) % 2;
            esp_vision_libs_image_buffer_t dst = {output[hw], bytes, w, h, w * 2, ESP_VISION_LIBS_RGB565_LE};
            force_cpu = !hw && scale == 1;
            int64_t start = esp_timer_get_time();
            if (hw && client) {
                ESP_ERROR_CHECK(ppa_do_scale_rotate_mirror(client, &job));
                ESP_ERROR_CHECK(esp_cache_msync(output[hw], bytes, ESP_CACHE_MSYNC_FLAG_DIR_M2C));
            } else {
                OK(esp_vision_libs_image_resize(context, &src, &roi, &resize, &dst));
            }
            us[hw][i] = esp_timer_get_time() - start;
        }
        vTaskDelay(1);
    }
    force_cpu = false;
    CHECK(srm_calls == (scale == 1 ? WARMUP + SAMPLES : 0));
    unsigned mismatch = 0;
    for (int i = 0; i < w * h; ++i) {
        mismatch += output[0][i] != output[1][i];
    }
    printf("SRM w=%d h=%d scale=%.2f mismatch=%u pixels=%d\n", w, h, scale, mismatch, w * h);
    CHECK(scale != 1 || mismatch == 0);
    report("srm", "cpu", w, h, us[0]);
    report("srm", client ? "idf" : "libs_ppa", w, h, us[1]);
    if (client) {
        ESP_ERROR_CHECK(ppa_unregister_client(client));
    }
    free(input);
    free(output[0]);
    free(output[1]);
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(2200));
    printf("ACCEL_BEGIN samples=%d warmup=%d\n", SAMPLES, WARMUP);
    const esp_vision_libs_context_config_t limits = {
        .workspace_psram_bytes = 2 * 1024 * 1024,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    OK(esp_vision_libs_context_create(&limits, &context));
    jpeg_pair(240, 320);
    jpeg_pair(480, 480);
    jpeg_extra(true);
    jpeg_extra(false);
    draw_pair(320);
    draw_pair(480);
    srm_pair(480, 480, 1);
    srm_pair(480, 640, 0.5f);
    srm_pair(240, 240, 2);
    OK(esp_vision_libs_context_destroy(&context));
#ifdef VISION_P4_DIAGNOSTIC
    run_decode();
    run_operators();
    run_software();
    run_helpers();
#endif
    printf("ACCEL_PASS\n");
}
