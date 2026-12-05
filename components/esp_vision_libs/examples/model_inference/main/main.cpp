/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs.h"
#include <array>
#include <cinttypes>
#include <cstdio>
#include <new>
#include <vector>

#if !ESP_VISION_LIBS_HAS_ESPDL || !ESP_VISION_LIBS_HAS_IMAGE
#error "The model_inference example requires ESP_VISION_LIBS_ESPDL and ESP_VISION_LIBS_IMAGE"
#endif

extern const uint8_t model_start[] asm("_binary_example_model_start");
extern const uint8_t model_end[] asm("_binary_example_model_end");

static uint32_t checksum(const void *data, size_t bytes)
{
    uint32_t hash = UINT32_C(2166136261);
    const auto *pixels = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < bytes; ++i) {
        hash = (hash ^ pixels[i]) * UINT32_C(16777619);
    }
    return hash;
}

static esp_vision_libs_status_t infer(esp_vision_libs_context_t context, esp_vision_libs_model_t model)
{
    esp_vision_libs_model_info_t info{};
    auto status = esp_vision_libs_model_get_info(model, &info);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!info.can_run_image || !info.output_count) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    std::printf("MODEL inputs=%zu outputs=%zu weights=%zu arena=%zu\n",
                info.input_count, info.output_count, info.weights_size_bytes, info.arena_bytes);

    constexpr uint32_t width = 64, height = 48;
    std::vector<uint8_t> pixels(width * height);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            pixels[y * width + x] = uint8_t(x * 3 + y * 5);
        }
    }
    const esp_vision_libs_image_view_t source{pixels.data(), pixels.size(), width, height, width, ESP_VISION_LIBS_GRAY8};
    std::vector<uint8_t> filtered(pixels.size());
    esp_vision_libs_image_buffer_t canvas{filtered.data(), filtered.size(), width, height, width, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_filter_config_t filter{};
    filter.radius = 1;
    status = esp_vision_libs_image_mean(context, &source, nullptr, &filter, &canvas);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    // The filter initialized the full compact canvas. This descriptor borrows it without a copy.
    esp_vision_libs_image_view_t image{};
    status = esp_vision_libs_image_buffer_as_view(&canvas, filtered.size(), &image);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    esp_vision_libs_preprocess_config_t preprocess{};
    for (float &value : preprocess.std) {
        value = 255.0f;
    }
    preprocess.letterbox = true;
    preprocess.pad = {114, 114, 114};
    preprocess.interpolation = ESP_VISION_LIBS_NEAREST;

    // Outputs stay caller-owned. Metadata names and dimensions expire at unload.
    std::vector<std::vector<uint8_t>> storage(info.output_count);
    std::vector<esp_vision_libs_tensor_buffer_t> outputs(info.output_count);
    for (size_t i = 0; i < info.output_count; ++i) {
        esp_vision_libs_tensor_info_t tensor{};
        status = esp_vision_libs_model_get_tensor_info(model, ESP_VISION_LIBS_OUTPUT, i, &tensor);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
        storage[i].resize(tensor.size_bytes);
        outputs[i] = {storage[i].data(), storage[i].size(), 0, 0};
        std::printf("OUTPUT index=%zu name=%s dtype=%d bytes=%zu\n", i, tensor.name, int(tensor.dtype), tensor.size_bytes);
    }
    status = esp_vision_libs_model_run_image(model, &image, &preprocess, outputs.data(), outputs.size(), nullptr);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    for (size_t i = 0; i < outputs.size(); ++i) {
        std::printf("RAW index=%zu bytes=%zu fnv1a=%08" PRIx32 "\n", i, outputs[i].size_bytes,
                    checksum(outputs[i].data, outputs[i].size_bytes));
    }

    // Task selection and preprocessing belong to this call, not model loading.
    constexpr size_t capacity = 10;
    const esp_vision_libs_detector_config_t detector{ESP_VISION_LIBS_DETECTOR_ESPDET, preprocess, capacity};
    status = esp_vision_libs_detector_validate(model, &detector);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    std::array<esp_vision_libs_detection_t, capacity> items{};
    esp_vision_libs_detection_buffer_t detections{items.data(), items.size(), 0, 0};
    const esp_vision_libs_detect_config_t options{0.5f, 0.7f, capacity};
    status = esp_vision_libs_detector_run(model, &image, &detector, &options, &detections);
    if (status == ESP_VISION_LIBS_OK) {
        std::printf("DETECTIONS count=%zu\n", detections.count);
        for (size_t i = 0; i < detections.count; ++i) {
            const auto &item = items[i];
            std::printf("BOX x=%" PRId32 " y=%" PRId32 " w=%" PRId32 " h=%" PRId32 " score=%.6f class=%" PRId32 "\n",
                        item.box.x, item.box.y, item.box.width, item.box.height, double(item.score), item.class_id);
            // Detection has completed: there are no active readers of the borrowed view.
            const esp_vision_libs_draw_config_t style{{255, 255, 255}, 1, false};
            status = esp_vision_libs_draw_rectangle(context, &canvas, &item.box, &style);
            if (status != ESP_VISION_LIBS_OK) {
                return status;
            }
        }
    }
    if (status == ESP_VISION_LIBS_OK) {
        std::printf("CANVAS fnv1a=%08" PRIx32 "\n", checksum(canvas.data, canvas.capacity_bytes));
    }
    return status;
}

extern "C" void app_main(void)
{
    // Static handles remain available for application recovery if cleanup fails.
    static esp_vision_libs_context_t context = nullptr;
    static esp_vision_libs_model_t model = nullptr;
    esp_vision_libs_context_config_t context_config{};
    context_config.workspace_internal_bytes = 16 * 1024;
    context_config.workspace_psram_bytes = 1024 * 1024;
    context_config.persistent_internal_limit = 64 * 1024;
    context_config.persistent_psram_limit = 4 * 1024 * 1024;
    context_config.total_peak_internal_limit = 128 * 1024;
    context_config.total_peak_psram_limit = 6 * 1024 * 1024;
    auto status = esp_vision_libs_context_create(&context_config, &context);
    if (status == ESP_VISION_LIBS_OK) {
        esp_vision_libs_model_config_t config{};
        config.backend = ESP_VISION_LIBS_ESPDL;
        // IDF's embedded bytes need not have BORROW's 16-byte alignment.
        config.weights = {ESP_VISION_LIBS_MEMORY_COPY, nullptr, model_start, size_t(model_end - model_start)};
        config.arena_limit_bytes = 4 * 1024 * 1024;
        status = esp_vision_libs_model_load(context, &config, &model);
    }
    if (status == ESP_VISION_LIBS_OK) {
        try {
            status = infer(context, model);
        } catch (const std::bad_alloc &) {
            status = ESP_VISION_LIBS_NO_MEMORY;
        }
    }
    esp_vision_libs_status_t unload = ESP_VISION_LIBS_OK, destroy = ESP_VISION_LIBS_OK;
    if (model) {
        unload = esp_vision_libs_model_unload(&model);
    }
    if (context && unload == ESP_VISION_LIBS_OK) {
        destroy = esp_vision_libs_context_destroy(&context);
    }
    const bool passed = status == ESP_VISION_LIBS_OK && unload == ESP_VISION_LIBS_OK && destroy == ESP_VISION_LIBS_OK;
    std::printf("ESP_VISION_LIBS_MODEL_INFERENCE %s operation=%d unload=%d destroy=%d\n",
                passed ? "PASS" : "FAIL", int(status), int(unload), int(destroy));
}
