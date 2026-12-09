/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs/task/tracking.h"
#include "espdl_backend.hpp"
extern "C" {
#include "host_port.h"
}
#include <cassert>
#include <cstdio>
#include <cstring>

unsigned tracker_test_graphs = 0;
static const uint8_t *head_data;
static bool fail_head, fail_template;
esp_vision_libs_status_t evl_model_backend::image(esp_vision_libs_model_t, const esp_vision_libs_image_view_t *)
{
    return ESP_VISION_LIBS_UNSUPPORTED;
}
esp_vision_libs_status_t evl_espdl_graph(const evl_asset &asset, size_t limit, dl::Model **out, size_t *, size_t *)
{
    assert(asset.bytes == 128 && asset.data);
    if (asset.data[0] == 1 && fail_template) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    if (asset.data[0] == 3) {
        head_data = asset.data;
        if (fail_head) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
    }
    if (limit < asset.bytes) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    *out = new dl::Model;
    return ESP_VISION_LIBS_OK;
}

static void exercise(esp_vision_libs_source_kind_t kind, size_t fail_at, bool deferred = false,
                     size_t arena_limit = 4096)
{
    test_port_reset();
    alignas(16) uint8_t assets[3][128] {};
    assets[0][0] = 1; assets[1][0] = 2; assets[2][0] = 3;
    esp_vision_libs_context_config_t limits{};
    limits.workspace_psram_bytes = 4096;
    limits.persistent_internal_limit = limits.total_peak_internal_limit = 65536;
    limits.persistent_psram_limit = limits.total_peak_psram_limit = 65536;
    esp_vision_libs_context_t context = nullptr;
    assert(esp_vision_libs_context_create(&limits, &context) == ESP_VISION_LIBS_OK);
    esp_vision_libs_tracker_config_t config{};
    config.algorithm = ESP_VISION_LIBS_TRACKER_NANOTRACK;
    config.arena_limit_bytes = arena_limit;
    esp_vision_libs_asset_source_t *sources[] = {&config.template_model, &config.search_model, &config.head_model};
    for (size_t i = 0; i < 3; ++i) {
        *sources[i] = {kind, nullptr, assets[i], sizeof(assets[i])};
    }
    if (deferred) {
        config.template_model = {ESP_VISION_LIBS_MEMORY_BORROW, nullptr, nullptr, 0};
    }
    esp_vision_libs_memory_info_t before{}, after{};
    assert(esp_vision_libs_context_get_memory_info(context, &before) == ESP_VISION_LIBS_OK);
    if (fail_at) {
        test_port_fail_at(test_port_calls() + fail_at);
    }
    esp_vision_libs_tracker_t tracker = nullptr;
    const auto status = esp_vision_libs_tracker_create(context, &config, &tracker);
    test_port_fail_at(0);
    if (arena_limit < 256) {
        assert(status == ESP_VISION_LIBS_NO_MEMORY && !tracker);
    } else if (status == ESP_VISION_LIBS_OK) {
        assert(!fail_head && tracker);
        esp_vision_libs_memory_info_t loaded{};
        assert(esp_vision_libs_context_get_memory_info(context, &loaded) == ESP_VISION_LIBS_OK);
        assert(loaded.model_arena_bytes == 256);
        assert(loaded.borrowed_asset_bytes == (kind == ESP_VISION_LIBS_MEMORY_BORROW ? (deferred ? 2 * sizeof(assets[0]) : sizeof(assets)) : 0));
        uint8_t pixels[32 * 32] {};
        const esp_vision_libs_image_view_t image = {pixels, sizeof(pixels), 32, 32, 32, ESP_VISION_LIBS_GRAY8};
        const esp_vision_libs_track_config_t options = {0.5f};
        esp_vision_libs_track_result_t result{true, {1, 2, 3, 4}, 0.75f};
        assert(esp_vision_libs_tracker_update(tracker, &image, &options, &result) == ESP_VISION_LIBS_NOT_INITIALIZED);
        assert(result.valid && result.box.x == 1 && result.score == 0.75f);
        assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
        assert(esp_vision_libs_tracker_update(tracker, &image, &options, &result) == ESP_VISION_LIBS_BUSY);
        assert(result.valid && result.box.x == 1 && result.score == 0.75f);
        assert(esp_vision_libs_tracker_destroy(&tracker) == ESP_VISION_LIBS_BUSY && tracker);
        evl_context_leave(context);
        const esp_vision_libs_rect_t roi = {0, 0, 16, 16};
        if (deferred) {
            assert(esp_vision_libs_tracker_init(tracker, &image, &roi) == ESP_VISION_LIBS_INVALID_ARGUMENT);
            esp_vision_libs_asset_source_t source{ESP_VISION_LIBS_MEMORY_BORROW, nullptr, assets[0], sizeof(assets[0])};
            assert(esp_vision_libs_tracker_init_with_template_limit(tracker, &image, &roi, &source, 127) == ESP_VISION_LIBS_NO_MEMORY);
            assert(esp_vision_libs_tracker_init_with_template_limit(tracker, &image, &roi, &source, 128) == ESP_VISION_LIBS_OK);
            assert(tracker_test_graphs == 2);
            fail_template = true;
            assert(esp_vision_libs_tracker_init_with_template(tracker, &image, &roi, &source) == ESP_VISION_LIBS_MODEL_ERROR);
            fail_template = false;
            // A failed replacement preserves the previous target; template bytes
            // can be overwritten once initialization returns.
            std::memset(assets[0], 0x97, sizeof(assets[0]));
            esp_vision_libs_memory_info_t current{};
            assert(esp_vision_libs_context_get_memory_info(context, &current) == ESP_VISION_LIBS_OK);
            assert(current.borrowed_asset_bytes == loaded.borrowed_asset_bytes);
        } else {
            assert(esp_vision_libs_tracker_init(tracker, &image, &roi) == ESP_VISION_LIBS_OK);
        }
        assert(esp_vision_libs_tracker_update(tracker, &image, &options, &result) == ESP_VISION_LIBS_OK);
        assert(result.valid && result.box.width == 3 && result.score == 0.75f);
        auto unsupported = image;
        unsupported.format = ESP_VISION_LIBS_BAYER_BGGR8;
        assert(esp_vision_libs_tracker_update(tracker, &unsupported, &options, &result) == ESP_VISION_LIBS_UNSUPPORTED);
        assert(result.valid && result.box.width == 3 && result.score == 0.75f);
        uint8_t sentinel[128]; std::memcpy(sentinel, head_data, sizeof(sentinel));
        auto *alias = reinterpret_cast<esp_vision_libs_track_result_t *>(const_cast<uint8_t *>(head_data));
        assert(esp_vision_libs_tracker_update(tracker, &image, &options, alias) == ESP_VISION_LIBS_INVALID_ARGUMENT);
        assert(std::memcmp(sentinel, head_data, sizeof(sentinel)) == 0);
        assert(esp_vision_libs_tracker_destroy(&tracker) == ESP_VISION_LIBS_OK && !tracker);
    } else {
        assert(!tracker && (status == ESP_VISION_LIBS_NO_MEMORY || status == ESP_VISION_LIBS_MODEL_ERROR));
    }
    assert(esp_vision_libs_context_get_memory_info(context, &after) == ESP_VISION_LIBS_OK);
    assert(after.owned_internal_current == before.owned_internal_current);
    assert(after.owned_psram_current == before.owned_psram_current && after.borrowed_asset_bytes == 0);
    assert(tracker_test_graphs == 0);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK && !context);
    assert(test_port_blocks() == 0);
}

int main()
{
    for (const auto kind : {
                ESP_VISION_LIBS_MEMORY_COPY, ESP_VISION_LIBS_MEMORY_BORROW
            }) {
        exercise(kind, 0);
        exercise(kind, 0, true, 384);
        exercise(kind, 0, false, 255);
        fail_head = true;
        exercise(kind, 0);
        fail_head = false;
        for (size_t failure = 1; failure <= 5; ++failure) {
            exercise(kind, failure);
        }
    }
    std::puts("TRACKER_ASSETS_PASS");
}
