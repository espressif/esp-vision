/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs/task/ocr.h"
#include "esp_heap_caps.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdio>
#include <cstring>

extern const uint8_t model_start[] asm("_binary_ocr_model_start");
extern const uint8_t model_end[] asm("_binary_ocr_model_end");
extern const uint8_t chars[] asm("_binary_dictionary_start");
extern const uint8_t chars_end[] asm("_binary_dictionary_end");

static constexpr size_t bytes = 320 * 48 * 2;

static void resources(const char *phase)
{
    constexpr auto internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    constexpr auto external = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    printf("HEAP %s %u %u %u %u %u\n", phase,
           unsigned(heap_caps_get_free_size(internal)), unsigned(heap_caps_get_largest_free_block(internal)),
           unsigned(heap_caps_get_free_size(external)), unsigned(heap_caps_get_largest_free_block(external)),
           unsigned(uxTaskGetStackHighWaterMark(nullptr)));
}

static void prepare(uint16_t *image, int variant)
{
    // Draw ESP32 in five columns per glyph, with asymmetric color channels.
    static const uint8_t glyphs[][7] = {
        {31, 16, 16, 30, 16, 16, 31}, {15, 16, 16, 14, 1, 1, 30},
        {30, 17, 17, 30, 16, 16, 16}, {30, 1, 1, 14, 1, 1, 30}, {14, 17, 1, 2, 4, 8, 31}
    };
    std::memset(image, 255, bytes);
    if (variant) {
        for (int y = 0; y < 35; ++y) {
            for (int x = 0; x < 150; ++x) {
                int column = x / 5 % 6;
                if (column < 5 && (glyphs[x / 30][y / 5] & (16 >> column))) {
                    image[(y + 6) * 320 + x + 8] = 0x0010;
                }
            }
        }
    }
}

static esp_vision_libs_status_t measure(esp_vision_libs_model_t model, uint16_t *pixels, uint8_t *raw, size_t length)
{
    esp_vision_libs_ocr_recognizer_config_t cfg{};
    cfg.input.profile = ESP_VISION_LIBS_OCR_RECOGNIZE_CTC;
    cfg.input.preprocess.rgb_swap = true;
    cfg.input.preprocess.interpolation = ESP_VISION_LIBS_NEAREST;
    for (int i = 0; i < 3; ++i) {
        cfg.input.preprocess.mean[i] = cfg.input.preprocess.std[i] = 127.5f;
    }
    cfg.dictionary = {chars, size_t(chars_end - chars)};
    uint8_t text[256];
    cfg.max_text_bytes = sizeof(text);
    esp_vision_libs_ocr_recognize_config_t options{0, sizeof(text)};
    esp_vision_libs_bytes_buffer_t output{text, sizeof(text), 0, 0};
    esp_vision_libs_tensor_buffer_t logits{raw, length, 0, 0};
    esp_vision_libs_ocr_text_t result{};
    esp_vision_libs_image_view_t line{pixels, bytes, 320, 48, 640, ESP_VISION_LIBS_RGB565_LE};
    auto rc = esp_vision_libs_ocr_recognizer_validate(model, &cfg);
    if (rc != ESP_VISION_LIBS_OK) {
        return rc;
    }
    for (int variant = 0; variant < 2; ++variant) {
        for (int i = -1; i < 3; ++i) {
            int64_t start = esp_timer_get_time();
            prepare(pixels, variant);
            int64_t prepared = esp_timer_get_time();
            rc = esp_vision_libs_ocr_recognizer_run_raw(model, &line, &cfg.input, &logits, 1);
            int64_t copied = esp_timer_get_time();
            if (rc != ESP_VISION_LIBS_OK || logits.size_bytes != length) {
                return ESP_VISION_LIBS_BACKEND_ERROR;
            }
            rc = esp_vision_libs_ocr_recognizer_run(model, &line, &cfg, &options, &result, &output);
            int64_t decoded = esp_timer_get_time();
            if (rc != ESP_VISION_LIBS_OK) {
                return rc;
            }
            printf("OCR %d %d %u %u %u %08x %08x %u %.9g ", variant, i, unsigned(prepared - start),
                   unsigned(copied - prepared), unsigned(decoded - copied),
                   unsigned(esp_rom_crc32_le(0, reinterpret_cast<uint8_t *>(pixels), bytes)),
                   unsigned(esp_rom_crc32_le(0, raw, length)), unsigned(length), double(result.score));
            for (size_t j = 0; j < output.size_bytes; ++j) {
                printf("%02x", text[j]);
            }
            printf(".\n");
        }
        resources("inference");
    }
    // An undersized destination must leave the caller's storage untouched.
    text[0] = 42;
    output.capacity_bytes = 0;
    rc = esp_vision_libs_ocr_recognizer_run(model, &line, &cfg, &options, &result, &output);
    if (rc != ESP_VISION_LIBS_BUFFER_TOO_SMALL || !output.required_bytes || text[0] != 42) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    output.capacity_bytes = sizeof(text);
    return esp_vision_libs_ocr_recognizer_run(model, &line, &cfg, &options, &result, &output);
}

extern "C" void app_main()
{
    resources("before");
    esp_vision_libs_context_t ctx = nullptr;
    esp_vision_libs_model_t model = nullptr;
    esp_vision_libs_context_config_t cfg{};
    cfg.workspace_psram_bytes = 16 * 1024;
    cfg.persistent_internal_limit = 256 * 1024;
    cfg.total_peak_internal_limit = 512 * 1024;
    cfg.persistent_psram_limit = 16 * 1024 * 1024;
    cfg.total_peak_psram_limit = 18 * 1024 * 1024;
    auto rc = esp_vision_libs_context_create(&cfg, &ctx);
    esp_vision_libs_model_config_t load{};
    load.backend = ESP_VISION_LIBS_ESPDL;
    load.weights = {ESP_VISION_LIBS_MEMORY_COPY, nullptr, model_start, size_t(model_end - model_start)};
    load.arena_limit_bytes = 16 * 1024 * 1024;
    if (rc == ESP_VISION_LIBS_OK) {
        rc = esp_vision_libs_model_load(ctx, &load, &model);
    }
    esp_vision_libs_tensor_info_t output{};
    if (rc == ESP_VISION_LIBS_OK) {
        rc = esp_vision_libs_model_get_tensor_info(model, ESP_VISION_LIBS_OUTPUT, 0, &output);
    }
    if (rc == ESP_VISION_LIBS_OK) {
        constexpr auto caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
        auto *pixels = static_cast<uint16_t *>(heap_caps_malloc(bytes, caps));
        auto *raw = static_cast<uint8_t *>(heap_caps_malloc(output.size_bytes, caps));
        resources("loaded");
        rc = pixels && raw ? measure(model, pixels, raw, output.size_bytes) : ESP_VISION_LIBS_NO_MEMORY;
        heap_caps_free(raw);
        heap_caps_free(pixels);
    }
    auto unload = model ? esp_vision_libs_model_unload(&model) : ESP_VISION_LIBS_OK;
    auto destroy = ctx && !model ? esp_vision_libs_context_destroy(&ctx) : ESP_VISION_LIBS_OK;
    resources("after");
    printf("END %d %d %d\n%s\n", int(rc), int(unload), int(destroy), rc || unload || destroy ? "OCR_FAIL" : "OCR_PASS");
}
