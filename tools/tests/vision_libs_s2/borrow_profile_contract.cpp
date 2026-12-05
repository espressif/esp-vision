/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "borrow_profile_contract.h"
#include "esp_vision_libs/image/transform.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/math.h"
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/statistics.h"
#include "esp_vision_libs/model/model.h"
#include "system_heap_contract.h"
#include "esp_memory_utils.h"
#include <cstdio>
#include <cstring>
#include <vector>

#define CHECK(c) do { if (!(c)) { std::printf("S2_BORROW_PROFILE_FAIL %s:%d %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
#define OK(c) do { const int64_t started = esp_timer_get_time(); const auto status = (c); if (status != ESP_VISION_LIBS_OK) { std::printf("S2_BORROW_STATUS status=%d line=%d\n", int(status), __LINE__); } CHECK(status == ESP_VISION_LIBS_OK); s2_test_after_call(#c, started); } while (0)

namespace {
struct Handles {
    esp_vision_libs_context_t context = nullptr;
    esp_vision_libs_model_t model = nullptr;
    uint8_t *ram = nullptr;
    ~Handles()
    {
        if (model) {
            esp_vision_libs_model_unload(&model);
        }
        if (context) {
            esp_vision_libs_context_destroy(&context);
        }
        heap_caps_free(ram);
    }
};
struct Observation {
    size_t system_psram, owned_psram;
};
static uint32_t digest(const uint8_t *data, size_t bytes)
{
    uint32_t value = 2166136261U;
    for (size_t i = 0; i < bytes; ++i) {
        value = (value ^ data[i]) * 16777619U;
    }
    return value;
}
static bool zero(esp_vision_libs_profile_memory_t value)
{
    return value.internal_bytes == 0 && value.psram_bytes == 0 && value.flash_bytes == 0;
}
static int observe(Handles &handles, esp_vision_libs_model_config_t &config,
                   esp_vision_libs_asset_source_t &asset, size_t fbs_bytes,
                   const char *name, Observation &observation)
{
    esp_vision_libs_memory_info_t before{}, loaded{}, after{};
    OK(esp_vision_libs_context_get_memory_info(handles.context, &before));
    s2_system_heap heap_before{}, heap_loaded{};
    CHECK(s2_stable_system_heap(&heap_before));
    config.weights = asset;
    OK(esp_vision_libs_model_load(handles.context, &config, &handles.model));
    CHECK(s2_stable_system_heap(&heap_loaded));
    OK(esp_vision_libs_context_get_memory_info(handles.context, &loaded));
    CHECK(!loaded.accounting_complete);
    CHECK(loaded.borrowed_asset_bytes == (asset.kind == ESP_VISION_LIBS_MEMORY_BORROW ? asset.size_bytes : 0));
    CHECK(heap_before.psram_free >= heap_loaded.psram_free);
    observation = {heap_before.psram_free - heap_loaded.psram_free,
                   loaded.owned_psram_current - before.owned_psram_current
                  };
    {
        esp_vision_libs_model_profile_t profile{};
        esp_vision_libs_module_profile_buffer_t modules{};
        CHECK(esp_vision_libs_model_get_profile(handles.model, &profile, &modules) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
        CHECK(modules.required_count > 0 && modules.count == 0);
        std::vector<esp_vision_libs_module_profile_t> storage(modules.required_count);
        modules.items = storage.data(); modules.capacity = storage.size();
        OK(esp_vision_libs_model_get_profile(handles.model, &profile, &modules));
        CHECK(!profile.latency_valid && profile.total_latency_us == 0);
        CHECK(zero(profile.parameter_copy));
        const bool psram = asset.kind == ESP_VISION_LIBS_MEMORY_COPY || esp_ptr_external_ram(asset.data);
        const bool dram = !psram && esp_ptr_in_dram(asset.data);
        CHECK(profile.fbs_model.psram_bytes == (psram ? fbs_bytes : 0));
        CHECK(profile.fbs_model.internal_bytes == (dram ? fbs_bytes : 0));
        CHECK(profile.fbs_model.flash_bytes == ((!psram && !dram) ? fbs_bytes : 0));
        CHECK(profile.total.internal_bytes >= profile.fbs_model.internal_bytes + profile.variable.internal_bytes);
        CHECK(profile.total.psram_bytes >= profile.fbs_model.psram_bytes + profile.variable.psram_bytes);
        CHECK(profile.total.flash_bytes == profile.fbs_model.flash_bytes);
        std::printf("S2_BORROW_PROFILE case=%s fbs_internal=%zu fbs_psram=%zu fbs_flash=%zu total_psram=%zu system_psram=%zu owned_psram=%zu borrowed=%zu\n",
                    name, profile.fbs_model.internal_bytes, profile.fbs_model.psram_bytes, profile.fbs_model.flash_bytes,
                    profile.total.psram_bytes, observation.system_psram, observation.owned_psram, loaded.borrowed_asset_bytes);
    }
    OK(esp_vision_libs_model_unload(&handles.model)); handles.model = nullptr;
    OK(esp_vision_libs_context_get_memory_info(handles.context, &after));
    CHECK(after.owned_internal_current == before.owned_internal_current && after.owned_psram_current == before.owned_psram_current);
    CHECK(after.borrowed_asset_bytes == 0 && after.model_arena_bytes == 0);
    CHECK(s2_check_system_heap(heap_before));
    return 0;
}
}

extern "C" int vision_libs_s2_borrow_profile_contract(const uint8_t *weights, size_t bytes,
                                                      size_t arena_limit, bool require_flash_source)
{
    CHECK(weights && bytes >= 16 && std::memcmp(weights, "EDL2", 4) == 0 && (uintptr_t(weights) & 15U) == 0);
    uint32_t fbs_bytes = 0; std::memcpy(&fbs_bytes, weights + 8, sizeof(fbs_bytes));
    CHECK(fbs_bytes > 0 && fbs_bytes <= bytes - 16 && bytes <= (SIZE_MAX - 1024 * 1024) / 4);
    const bool flash = esp_ptr_in_drom(weights) && !esp_ptr_external_ram(weights) && !esp_ptr_in_dram(weights);
    CHECK(!require_flash_source || flash);
    const uint32_t original = digest(weights, bytes);
    Handles handles;
    handles.ram = static_cast<uint8_t *>(heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    CHECK(handles.ram && esp_ptr_external_ram(handles.ram));
    std::memcpy(handles.ram, weights, bytes);
    esp_vision_libs_context_config_t limits{};
    limits.persistent_internal_limit = limits.total_peak_internal_limit = 256 * 1024;
    limits.persistent_psram_limit = limits.total_peak_psram_limit = bytes * 4 + 1024 * 1024;
    OK(esp_vision_libs_context_create(&limits, &handles.context));
    esp_vision_libs_asset_source_t asset{ESP_VISION_LIBS_MEMORY_BORROW, nullptr, weights, bytes};
    esp_vision_libs_model_config_t config{};
    config.backend = ESP_VISION_LIBS_ESPDL; config.weights = asset; config.arena_limit_bytes = arena_limit;
    /* Warm backend-global registries before requiring complete heap recovery. */
    OK(esp_vision_libs_model_load(handles.context, &config, &handles.model));
    OK(esp_vision_libs_model_unload(&handles.model)); handles.model = nullptr;
    Observation source{}, borrowed{}, copied{};
    CHECK(observe(handles, config, asset, fbs_bytes, "source_borrow", source) == 0);
    asset.data = handles.ram;
    CHECK(observe(handles, config, asset, fbs_bytes, "psram_borrow", borrowed) == 0);
    asset.kind = ESP_VISION_LIBS_MEMORY_COPY;
    CHECK(observe(handles, config, asset, fbs_bytes, "psram_copy", copied) == 0);
    CHECK(copied.owned_psram >= borrowed.owned_psram + bytes);
    CHECK(copied.system_psram >= borrowed.system_psram + bytes);
    const size_t owned_delta = copied.owned_psram - borrowed.owned_psram;
    const size_t system_delta = copied.system_psram - borrowed.system_psram;
    /* The extra asset allocation has allocator metadata/alignment beyond the
     * component's charged bytes. Do not permit an extra model-sized copy. */
    CHECK(owned_delta > system_delta ? owned_delta - system_delta <= 1024 : system_delta - owned_delta <= 1024);
    CHECK(digest(weights, bytes) == original && digest(handles.ram, bytes) == original);
    std::printf("VISION_LIBS_S2_BORROW_PROFILE_PASS flash_tested=%d asset_bytes=%zu extra_owned=%zu extra_system=%zu\n",
                int(flash), bytes, owned_delta, system_delta);
    return 0;
}
