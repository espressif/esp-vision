/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs.h"
#include "esp_heap_caps.h"

#include <array>
#include <cinttypes>
#include <cstdio>
#include <new>
#include <vector>

#define CHECK(condition) do { if (!(condition)) { std::printf("NATIVE_LIBS_DETAIL line=%d expression=%s\n", __LINE__, #condition); return false; } } while (0)
#define OK(operation) CHECK((operation) == ESP_VISION_LIBS_OK)

#if ESP_VISION_LIBS_HAS_ESPDL
extern const uint8_t face_start[] asm("_binary_face_start");
extern const uint8_t face_end[] asm("_binary_face_end");
#endif
#if ESP_VISION_LIBS_HAS_TFLITE
extern const uint8_t sine_start[] asm("_binary_sine_start");
extern const uint8_t sine_end[] asm("_binary_sine_end");

#endif

static esp_vision_libs_context_config_t model_budget()
{
    esp_vision_libs_context_config_t cfg{};
    cfg.workspace_internal_bytes = 16 * 1024;
    cfg.persistent_internal_limit = 96 * 1024;
    cfg.total_peak_internal_limit = 128 * 1024;
    cfg.persistent_psram_limit = 6 * 1024 * 1024;
    cfg.total_peak_psram_limit = 7 * 1024 * 1024;
    return cfg;
}

static esp_vision_libs_model_config_t model_config(esp_vision_libs_backend_t backend)
{
    esp_vision_libs_model_config_t cfg{};
    cfg.backend = backend;
#if ESP_VISION_LIBS_HAS_ESPDL
    if (backend == ESP_VISION_LIBS_ESPDL) {
        cfg.weights = {ESP_VISION_LIBS_MEMORY_COPY, nullptr, face_start, size_t(face_end - face_start)};
        cfg.arena_limit_bytes = 4 * 1024 * 1024;
    }
#endif
#if ESP_VISION_LIBS_HAS_TFLITE
    if (backend == ESP_VISION_LIBS_TFLITE) {
        cfg.weights = {ESP_VISION_LIBS_MEMORY_COPY, nullptr, sine_start, size_t(sine_end - sine_start)};
        cfg.arena_limit_bytes = 32 * 1024;
    }
#endif
    return cfg;
}

#if ESP_VISION_LIBS_HAS_ESPDL
static esp_vision_libs_detector_config_t detector_config()
{
    esp_vision_libs_detector_config_t cfg{};
    cfg.profile = ESP_VISION_LIBS_DETECTOR_ESPDET;
    cfg.preprocess.interpolation = ESP_VISION_LIBS_NEAREST;
    for (float &value : cfg.preprocess.std) {
        value = 255.0f;
    }
    cfg.max_results = 4;
    return cfg;
}

#endif

static bool same_allocations(const esp_vision_libs_memory_info_t &a, const esp_vision_libs_memory_info_t &b)
{
    return a.owned_internal_current == b.owned_internal_current && a.owned_psram_current == b.owned_psram_current
           && a.model_arena_bytes == b.model_arena_bytes && a.borrowed_asset_bytes == b.borrowed_asset_bytes
           && a.workspace_internal_reserved == b.workspace_internal_reserved && a.workspace_psram_reserved == b.workspace_psram_reserved;
}

#if ESP_VISION_LIBS_HAS_TFLITE
static bool sine_oracle(esp_vision_libs_model_t model)
{
    // The independent integer oracle in vision_libs_s2/sine_oracle.py.
    static const int8_t samples[] = {-128, -96, -64, -32, 0, 32, 64, 96, 127};
    static const int8_t expected[] = {4, 89, 127, 91, 5, -81, -128, -73, -9};
    esp_vision_libs_tensor_info_t input{}, output{};
    OK(esp_vision_libs_model_get_tensor_info(model, ESP_VISION_LIBS_INPUT, 0, &input));
    OK(esp_vision_libs_model_get_tensor_info(model, ESP_VISION_LIBS_OUTPUT, 0, &output));
    CHECK(input.dtype == ESP_VISION_LIBS_I8 && output.dtype == ESP_VISION_LIBS_I8);
    CHECK(input.size_bytes == 1 && output.size_bytes == 1);
    for (size_t i = 0; i < sizeof(samples); ++i) {
        int8_t result = 0;
        const esp_vision_libs_tensor_view_t in{samples + i, 1};
        esp_vision_libs_tensor_buffer_t out{&result, 1, 0, 0};
        OK(esp_vision_libs_model_run(model, &in, 1, &out, 1));
        CHECK(out.size_bytes == 1 && result == expected[i]);
    }
    return true;
}

#endif

#if ESP_VISION_LIBS_HAS_ESPDL
static bool face_oracle(esp_vision_libs_model_t model, uint32_t &fingerprint)
{
    constexpr size_t width = 64, height = 48;
    static std::array<uint8_t, width * height> image;
    for (size_t i = 0; i < image.size(); ++i) {
        image[i] = (i % width) * 3 + (i / width) * 5;
    }
    const esp_vision_libs_image_view_t view{image.data(), image.size(), width, height, width, ESP_VISION_LIBS_GRAY8};
    const auto cfg = detector_config();
    OK(esp_vision_libs_detector_validate(model, &cfg));
    esp_vision_libs_model_info_t info{};
    OK(esp_vision_libs_model_get_info(model, &info));
    CHECK(info.can_run_image && info.input_count == 1 && info.output_count > 0);
    std::vector<std::vector<uint8_t>> storage(info.output_count);
    std::vector<esp_vision_libs_tensor_buffer_t> out(info.output_count);
    for (size_t i = 0; i < info.output_count; ++i) {
        esp_vision_libs_tensor_info_t metadata{};
        OK(esp_vision_libs_model_get_tensor_info(model, ESP_VISION_LIBS_OUTPUT, i, &metadata));
        CHECK(metadata.size_bytes > 0);
        storage[i].resize(metadata.size_bytes);
        out[i] = {storage[i].data(), storage[i].size(), 0, 0};
    }
    OK(esp_vision_libs_model_run_image(model, &view, &cfg.preprocess, out.data(), out.size(), nullptr));
    const esp_vision_libs_detect_config_t options{0.5f, 0.7f, 4};
    std::array<esp_vision_libs_detection_t, 4> detections{};
    esp_vision_libs_detection_buffer_t result{detections.data(), detections.size(), 0, 0};
    OK(esp_vision_libs_detector_run(model, &view, &cfg, &options, &result));
    CHECK(result.count <= result.capacity && result.count == result.required_count);
    fingerprint = UINT32_C(2166136261);
    for (size_t i = 0; i < out.size(); ++i) {
        CHECK(out[i].size_bytes == storage[i].size());
        for (const auto byte : storage[i]) {
            fingerprint = (fingerprint ^ byte) * UINT32_C(16777619);
        }
    }
    return true;
}

#endif

[[maybe_unused]] static bool reload_rounds(esp_vision_libs_context_t ctx, esp_vision_libs_backend_t backend)
{
    const auto cfg = model_config(backend);
    uint32_t first = 0;
    for (unsigned round = 0; round < 10; ++round) {
        esp_vision_libs_memory_info_t before{}, after{};
        OK(esp_vision_libs_context_get_memory_info(ctx, &before));
        esp_vision_libs_model_t model = nullptr;
        OK(esp_vision_libs_model_load(ctx, &cfg, &model));
        uint32_t fingerprint = 0;
        bool valid = false;
        try {
#if ESP_VISION_LIBS_HAS_ESPDL
            if (backend == ESP_VISION_LIBS_ESPDL) {
                valid = face_oracle(model, fingerprint);
            }
#endif
#if ESP_VISION_LIBS_HAS_TFLITE
            if (backend == ESP_VISION_LIBS_TFLITE) {
                valid = sine_oracle(model);
            }
#endif
        } catch (const std::bad_alloc &) {
            valid = false;
        }
        OK(esp_vision_libs_model_unload(&model));
        OK(esp_vision_libs_context_get_memory_info(ctx, &after));
        CHECK(!model && valid && same_allocations(before, after));
        if (!round) {
            first = fingerprint;
        }
        CHECK(fingerprint == first);
        std::printf("NATIVE_MODEL_ROUND backend=%d round=%u fingerprint=%08" PRIx32 " largest_psram=%zu\n",
                    int(backend), round + 1, fingerprint, heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    }
    return true;
}

#if defined(CONFIG_IDF_TARGET_ESP32S31) && ESP_VISION_LIBS_HAS_ESPDL
static bool workspace_case(esp_vision_libs_context_config_t budget, bool capacity_failure, size_t &load_peak)
{
    const auto configuration = detector_config();
    const auto weights = model_config(ESP_VISION_LIBS_ESPDL);
    esp_vision_libs_context_t ctx = nullptr;
    OK(esp_vision_libs_context_create(&budget, &ctx));
    esp_vision_libs_model_t model = nullptr;
    bool valid = esp_vision_libs_model_load(ctx, &weights, &model) == ESP_VISION_LIBS_OK;
    esp_vision_libs_memory_info_t before{}, after{};
    if (valid) {
        valid = esp_vision_libs_context_get_memory_info(ctx, &before) == ESP_VISION_LIBS_OK;
    }
    if (valid) {
        const size_t largest_before = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
        const auto attempted = esp_vision_libs_espdet_prepare_workspace(model, &configuration);
        valid = esp_vision_libs_context_get_memory_info(ctx, &after) == ESP_VISION_LIBS_OK;
        std::printf("NATIVE_MODEL_WORKSPACE status=%d charge_before=%zu charge_after=%zu reservation=%zu"
                    " peak_before=%zu peak_after=%zu largest_before=%zu largest=%zu\n",
                    int(attempted), before.owned_psram_current, after.owned_psram_current,
                    after.workspace_psram_reserved, before.owned_psram_peak, after.owned_psram_peak,
                    largest_before, heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
        valid = valid && after.owned_psram_peak >= before.owned_psram_peak;
        if (capacity_failure) {
            valid = valid && attempted == ESP_VISION_LIBS_NO_MEMORY && same_allocations(before, after);
        } else {
            load_peak = before.owned_psram_peak;
            valid = valid && attempted == ESP_VISION_LIBS_OK && after.workspace_psram_reserved > 0;
            if (valid) {
                const auto duplicate = esp_vision_libs_espdet_prepare_workspace(model, &configuration);
                esp_vision_libs_memory_info_t after_duplicate{};
                const bool unchanged = esp_vision_libs_context_get_memory_info(ctx, &after_duplicate) == ESP_VISION_LIBS_OK
                                       && same_allocations(after, after_duplicate);
                std::printf("NATIVE_MODEL_WORKSPACE_DUPLICATE status=%d largest=%zu\n",
                            int(duplicate), heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
                valid = duplicate == ESP_VISION_LIBS_INVALID_ARGUMENT && unchanged;
            }
            if (valid) {
                uint32_t fingerprint = 0;
                try {
                    valid = face_oracle(model, fingerprint);
                } catch (const std::bad_alloc &) {
                    valid = false;
                }
                esp_vision_libs_memory_info_t after_inference{};
                const auto info = esp_vision_libs_context_get_memory_info(ctx, &after_inference);
                if (info == ESP_VISION_LIBS_OK) {
                    std::printf("NATIVE_MODEL_WORKSPACE_INFERENCE peak_after_inference=%zu largest=%zu\n",
                                after_inference.owned_psram_peak, heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
                }
                valid = valid && info == ESP_VISION_LIBS_OK && after_inference.owned_psram_peak >= after.owned_psram_peak;
            }
        }
    }
    if (model && esp_vision_libs_model_unload(&model) != ESP_VISION_LIBS_OK) {
        valid = false;
    }
    return esp_vision_libs_context_destroy(&ctx) == ESP_VISION_LIBS_OK && valid;
}

#endif

extern "C" void app_main(void)
{
    auto budget = model_budget();
#if defined(CONFIG_IDF_TARGET_ESP32S31) && ESP_VISION_LIBS_HAS_ESPDL
    size_t peak = 0;
    bool valid = workspace_case(budget, false, peak);
    auto restricted = budget;
    restricted.total_peak_psram_limit = restricted.persistent_psram_limit = peak;
    valid = valid && workspace_case(restricted, true, peak);
    for (unsigned round = 0; valid && round < 3; ++round) {
        valid = workspace_case(budget, false, peak);
    }
#if ESP_VISION_LIBS_HAS_TFLITE
    esp_vision_libs_context_t ctx = nullptr;
    if (valid) {
        valid = esp_vision_libs_context_create(&budget, &ctx) == ESP_VISION_LIBS_OK;
    }
    if (ctx) {
        valid = reload_rounds(ctx, ESP_VISION_LIBS_TFLITE) && valid;
        valid = esp_vision_libs_context_destroy(&ctx) == ESP_VISION_LIBS_OK && valid;
    }
#endif
    std::printf("NATIVE_LIBS_RESULT M2 %s\n", valid ? "PASS" : "FAIL");
#else
    budget.workspace_psram_bytes = 512 * 1024;
    esp_vision_libs_context_t ctx = nullptr;
    bool valid = esp_vision_libs_context_create(&budget, &ctx) == ESP_VISION_LIBS_OK;
    if (valid) {
#if ESP_VISION_LIBS_HAS_ESPDL
        valid = reload_rounds(ctx, ESP_VISION_LIBS_ESPDL);
#endif
#if ESP_VISION_LIBS_HAS_TFLITE
        valid = reload_rounds(ctx, ESP_VISION_LIBS_TFLITE) && valid;
#endif
        valid = esp_vision_libs_context_destroy(&ctx) == ESP_VISION_LIBS_OK && valid;
    }
#if ESP_VISION_LIBS_HAS_ESPDL && ESP_VISION_LIBS_HAS_TFLITE
    const char *name = "M1";
#elif ESP_VISION_LIBS_HAS_ESPDL
    const char *name = "M_ESPDL";
#else
    const char *name = "M_TFLITE";
#endif
    std::printf("NATIVE_LIBS_RESULT %s %s\n", name, valid ? "PASS" : "FAIL");
#endif
    std::puts("NATIVE_LIBS_END");
}
