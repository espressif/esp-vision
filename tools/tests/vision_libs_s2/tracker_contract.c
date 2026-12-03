/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "family_contract.h"
#include "system_heap_contract.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#define CHECK(c) do { if (!(c)) { printf("S2_TRACKER_FAIL %s:%d %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
#define OK(c) do { const int64_t check_started = esp_timer_get_time(); esp_vision_libs_status_t check_status = (c); if (check_status != ESP_VISION_LIBS_OK) { printf("S2_STATUS %s:%d status=%d\n", __FILE__, __LINE__, (int)check_status); } CHECK(check_status == ESP_VISION_LIBS_OK); s2_test_after_call(#c, check_started); } while (0)

static uint32_t borrowed_hash(const esp_vision_libs_asset_source_t *source)
{
    uint32_t hash = 2166136261U;
    if (source->kind != ESP_VISION_LIBS_MEMORY_BORROW) {
        return 0;
    }
    const uint8_t *data = source->data;
    for (size_t i = 0; i < source->size_bytes; ++i) {
        hash = (hash ^ data[i]) * 16777619U;
    }
    return hash;
}

int vision_libs_s2_tracker_contract(const esp_vision_libs_tracker_config_t *config,
                                    const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi)
{
    CHECK(config && image && roi);
    const uint32_t template_hash = borrowed_hash(&config->template_model);
    const uint32_t search_hash = borrowed_hash(&config->search_model);
    const uint32_t head_hash = borrowed_hash(&config->head_model);
    /* Independent old backend runs before Libs owns any model resources. */
    const float thresholds[] = {0.0f, 0.0f, 1.0f, 0.0f};
    esp_vision_libs_track_result_t expected[4] = {0};
    CHECK(vision_libs_s2_tracker_reference(config, image, roi, thresholds, 4, expected) == 0);
    CHECK(expected[0].valid && expected[1].valid && !expected[2].valid && expected[3].valid);
    esp_vision_libs_context_config_t limits = {0};
    limits.workspace_internal_bytes = 65536;
    limits.workspace_psram_bytes = 4 * 1024 * 1024;
    limits.persistent_internal_limit = 256 * 1024;
    limits.persistent_psram_limit = 8 * 1024 * 1024;
    limits.total_peak_internal_limit = 512 * 1024;
    limits.total_peak_psram_limit = 16 * 1024 * 1024;
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&limits, &context));
    esp_vision_libs_memory_info_t initial = {0}, initialized = {0}, after = {0};
    OK(esp_vision_libs_context_get_memory_info(context, &initial));
    esp_vision_libs_tracker_t tracker = NULL;
    esp_vision_libs_tracker_config_t invalid_algorithm = *config;
    invalid_algorithm.algorithm = ESP_VISION_LIBS_TRACKER_INVALID;
    CHECK(esp_vision_libs_tracker_create(context, &invalid_algorithm, &tracker) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(tracker == NULL);
    OK(esp_vision_libs_tracker_create(context, config, &tracker));
    esp_vision_libs_tracker_t existing_tracker = tracker;
    CHECK(esp_vision_libs_tracker_create(context, config, &tracker) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(tracker == existing_tracker);
    CHECK(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_BUSY);
    const esp_vision_libs_track_config_t operation = {0.0f};
    esp_vision_libs_track_result_t output = {0}, first = {0};
    CHECK(esp_vision_libs_tracker_update(tracker, image, &operation, &output) == ESP_VISION_LIBS_NOT_INITIALIZED);
    OK(esp_vision_libs_tracker_init(tracker, image, roi));
    OK(esp_vision_libs_context_get_memory_info(context, &initialized));
    CHECK(!initialized.accounting_complete);
    OK(esp_vision_libs_tracker_update(tracker, image, &operation, &first));
    CHECK(first.valid && isfinite(first.score) && first.score >= 0 && first.score <= 1);
    CHECK(first.box.width > 0 && first.box.height > 0);
    printf("S2_TRACK 0 %d %d %d %d %.9g\n", (int)first.box.x, (int)first.box.y, (int)first.box.width, (int)first.box.height, (double)first.score);
    for (unsigned iteration = 0; iteration < 3; ++iteration) {
        OK(esp_vision_libs_tracker_init(tracker, image, roi));
        OK(esp_vision_libs_tracker_update(tracker, image, &operation, &output));
        CHECK(output.valid == first.valid && output.box.x == first.box.x && output.box.y == first.box.y);
        CHECK(output.box.width == first.box.width && output.box.height == first.box.height && output.score == first.score);
        OK(esp_vision_libs_context_get_memory_info(context, &after));
        CHECK(after.owned_internal_current == initialized.owned_internal_current);
        CHECK(after.owned_psram_current == initialized.owned_psram_current);
    }
    OK(esp_vision_libs_tracker_init(tracker, image, roi));
    for (size_t i = 0; i < 4; ++i) {
        const esp_vision_libs_track_config_t step = {thresholds[i]};
        /* A rejected init must preserve the preceding valid tracking state. */
        const esp_vision_libs_rect_t invalid_roi = {-1, 0, 10, 10};
        CHECK(esp_vision_libs_tracker_init(tracker, image, &invalid_roi) == ESP_VISION_LIBS_INVALID_ARGUMENT);
        OK(esp_vision_libs_tracker_update(tracker, image, &step, &output));
        CHECK(output.valid == expected[i].valid);
        CHECK(output.box.x == expected[i].box.x && output.box.y == expected[i].box.y);
        CHECK(output.box.width == expected[i].box.width && output.box.height == expected[i].box.height);
        CHECK(fabsf(output.score - expected[i].score) <= 0.000001f);
        OK(esp_vision_libs_context_get_memory_info(context, &after));
        CHECK(after.owned_internal_current == initialized.owned_internal_current);
        CHECK(after.owned_psram_current == initialized.owned_psram_current);
    }
    CHECK(borrowed_hash(&config->template_model) == template_hash);
    CHECK(borrowed_hash(&config->search_model) == search_hash && borrowed_hash(&config->head_model) == head_hash);
    OK(esp_vision_libs_tracker_destroy(&tracker));
    CHECK(tracker == NULL);
    CHECK(esp_vision_libs_tracker_destroy(&tracker) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(borrowed_hash(&config->template_model) == template_hash);
    CHECK(borrowed_hash(&config->search_model) == search_hash && borrowed_hash(&config->head_model) == head_hash);
    OK(esp_vision_libs_context_get_memory_info(context, &after));
    CHECK(after.owned_internal_current == initial.owned_internal_current);
    CHECK(after.owned_psram_current == initial.owned_psram_current && after.borrowed_asset_bytes == 0);
    esp_vision_libs_tracker_config_t tiny = *config;
    tiny.arena_limit_bytes = 1;
    tracker = NULL;
    CHECK(esp_vision_libs_tracker_create(context, &tiny, &tracker) == ESP_VISION_LIBS_NO_MEMORY);
    CHECK(tracker == NULL);
    OK(esp_vision_libs_context_get_memory_info(context, &after));
    CHECK(after.owned_internal_current == initial.owned_internal_current);
    CHECK(after.owned_psram_current == initial.owned_psram_current);
    s2_system_heap system_before;
    CHECK(s2_stable_system_heap(&system_before));
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        tracker = NULL;
        CHECK(esp_vision_libs_tracker_create(context, &tiny, &tracker) == ESP_VISION_LIBS_NO_MEMORY && !tracker);
        OK(esp_vision_libs_context_get_memory_info(context, &after));
        CHECK(after.owned_internal_current == initial.owned_internal_current && after.owned_psram_current == initial.owned_psram_current);
        CHECK(after.borrowed_asset_bytes == 0 && s2_check_system_heap(system_before));
    }
    puts("S2_SYSTEM_HEAP_FAILURE_RECOVERY tracker attempts=8");
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_TRACKER_PASS");
    return 0;
}
