/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "family_contract.h"
#include "system_heap_contract.h"
#include "tracker_reference/nanotrack.cpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

/* This translation unit deliberately compiles the frozen pre-Libs backend,
 * not the production tracker. The ESP-DL runtime and model bytes are shared,
 * but preprocessing, quantization, decode and state evolution are independent. */
extern "C" int vision_libs_s2_tracker_reference(const esp_vision_libs_tracker_config_t *config,
                                                const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi,
                                                const float *thresholds, size_t count, esp_vision_libs_track_result_t *results)
{
    if (!config || !image || !roi || !thresholds || !results ||
            config->template_model.kind != ESP_VISION_LIBS_MEMORY_BORROW ||
            config->search_model.kind != ESP_VISION_LIBS_MEMORY_BORROW ||
            config->head_model.kind != ESP_VISION_LIBS_MEMORY_BORROW ||
            (image->format != ESP_VISION_LIBS_RGB565_LE && image->format != ESP_VISION_LIBS_GRAY8)) {
        return 1;
    }
    const size_t bpp = image->format == ESP_VISION_LIBS_GRAY8 ? 1 : 2;
    std::vector<uint8_t> packed(size_t(image->width) * image->height * bpp);
    for (uint32_t y = 0; y < image->height; ++y) {
        std::memcpy(packed.data() + size_t(y) * image->width * bpp,
                    static_cast<const uint8_t *>(image->data) + size_t(y) * image->stride_bytes, image->width * bpp);
    }
    const s2_legacy_image_view_t native{int(image->width), int(image->height), packed.data(), bpp == 1};
    auto search = std::make_unique<dl::Model>(static_cast<const char *>(config->search_model.data),
                                              fbs::MODEL_LOCATION_IN_FLASH_RODATA, 0, dl::MEMORY_MANAGER_GREEDY, nullptr, false);
    auto head = std::make_unique<dl::Model>(static_cast<const char *>(config->head_model.data),
                                            fbs::MODEL_LOCATION_IN_FLASH_RODATA, 0, dl::MEMORY_MANAGER_GREEDY, nullptr, false);
    auto tracker = std::make_unique<s2_legacy_esp_vision::NanoTrack>(search.get(), head.get());
    if (!tracker->valid()) {
        return 1;
    }
    {
        dl::Model model(static_cast<const char *>(config->template_model.data),
                        fbs::MODEL_LOCATION_IN_FLASH_RODATA, 0, dl::MEMORY_MANAGER_GREEDY, nullptr, false);
        const int64_t started = esp_timer_get_time();
        if (tracker->init(&native, {roi->x, roi->y, roi->width, roi->height}, &model) != ESP_OK) {
            return 1;
        }
        s2_test_after_call("legacy tracker.init", started);
    }
    for (size_t i = 0; i < count; ++i) {
        s2_legacy_esp_vision::nanotrack::Box box{};
        bool found = false;
        results[i] = {};
        const int64_t started = esp_timer_get_time();
        if (tracker->track(&native, thresholds[i], box, found) != ESP_OK) {
            return 1;
        }
        s2_test_after_call("legacy tracker.track", started);
        if (found) {
            /* Frozen public C contract uses an enclosing integer rectangle. */
            const int left = std::max(0, int(std::floor(box.x)));
            const int top = std::max(0, int(std::floor(box.y)));
            const int right = std::min(int(image->width), int(std::ceil(box.x + box.w)));
            const int bottom = std::min(int(image->height), int(std::ceil(box.y + box.h)));
            results[i] = {true, {left, top, std::max(0, right - left), std::max(0, bottom - top)}, box.score};
        }
        std::printf("S2_TRACK_REFERENCE %zu %d %d %d %d %.9g %d\n", i,
                    int(results[i].box.x), int(results[i].box.y), int(results[i].box.width), int(results[i].box.height),
                    double(results[i].score), int(results[i].valid));
    }
    return 0;
}
