/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "py_libs_model.h"
#include "py_libs.h"
#include "py/runtime.h"
#include "file_utils.h"
#include "ev_memory.h"
#include "esp_log.h"
#include <stdlib.h>
#include <string.h>

static py_libs_owner_t *owners;

py_libs_owner_t *py_libs_owner_new(size_t workspace_bytes)
{
    esp_vision_libs_context_t context = py_libs_context(workspace_bytes);
    py_libs_owner_t *owner = esp_vision_memory_malloc_preferred(sizeof(*owner), MALLOC_CAP_8BIT,
                                                                ESP_VISION_MEMORY_PREFER_SPIRAM);
    if (!owner) {
        py_libs_finish(context, ESP_VISION_LIBS_NO_MEMORY);
    }
    memset(owner, 0, sizeof(*owner));
    owner->context = context;
    owner->next = owners;
    owners = owner;
    return owner;
}

esp_vision_libs_status_t py_libs_owner_close(py_libs_owner_t **address)
{
    py_libs_owner_t *owner = *address;
    if (!owner) {
        return ESP_VISION_LIBS_OK;
    }
    esp_vision_libs_status_t status = ESP_VISION_LIBS_OK;
#if ESP_VISION_LIBS_HAS_TRACKING
    if (owner->tracker) {
        status = esp_vision_libs_tracker_destroy(&owner->tracker);
    }
#endif
    if (status == ESP_VISION_LIBS_OK && owner->model) {
        status = esp_vision_libs_model_unload(&owner->model);
    }
    if (status == ESP_VISION_LIBS_OK) {
        status = esp_vision_libs_context_destroy(&owner->context);
    }
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    // Borrowed native assets outlive every model/tracker, including partial close.
    for (size_t i = 0; i < 3; ++i) {
        free(owner->assets[i]);
    }
    py_libs_owner_t **entry = &owners;
    while (*entry != owner) {
        entry = &(*entry)->next;
    }
    *entry = owner->next;
    free(owner);
    *address = NULL;
    return ESP_VISION_LIBS_OK;
}

static void owner_abort(void *opaque)
{
    py_libs_owner_guard_t *guard = opaque;
    // A BUSY owner remains registered and retains all borrowed asset bytes.
    (void)py_libs_owner_close(guard->owner);
}

void py_libs_owner_guard(py_libs_owner_guard_t *guard, py_libs_owner_t **owner)
{
    guard->owner = owner;
    nlr_push_jump_callback(&guard->callback, owner_abort);
}

esp_vision_libs_asset_source_t py_libs_owner_asset(py_libs_owner_t *owner, size_t slot, const char *path)
{
    file_t file = {0};
    file_guard_t guard;
    file_guard_begin(&guard, &file);
    file_open(&file, path, false, FA_READ | FA_OPEN_EXISTING);
    size_t size = file_size(&file);
    if (slot >= 3 || owner->assets[slot] || !size) {
        mp_raise_ValueError(MP_ERROR_TEXT("Invalid model asset"));
    }
    owner->assets[slot] = esp_vision_memory_aligned_alloc_caps(16, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!owner->assets[slot]) {
        owner->assets[slot] = esp_vision_memory_aligned_alloc_caps(16, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (!owner->assets[slot]) {
        py_libs_check(ESP_VISION_LIBS_NO_MEMORY);
    }
    owner->asset_sizes[slot] = size;
    file_read(&file, owner->assets[slot], size);
    file_close(&file);
    nlr_pop_jump_callback(false);
    return (esp_vision_libs_asset_source_t) {
        .kind = ESP_VISION_LIBS_MEMORY_BORROW, .data = owner->assets[slot], .size_bytes = size,
    };
}

void py_libs_owner_load(py_libs_owner_t *owner, esp_vision_libs_backend_t backend)
{
    // ESP-DL allocates exact, separate arenas after planning. Its aggregate
    // limit must be independent of the largest block in either heap.
    const size_t arena_limit = 16 * 1024 * 1024;
    size_t capacity = arena_limit;
    if (backend != ESP_VISION_LIBS_ESPDL) {
        capacity = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!capacity) {
            capacity = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
        }
        if (capacity > arena_limit) {
            capacity = arena_limit;
        }
        // TFLite probes with a single block before trimming the reservation.
        capacity = capacity > 64 * 1024 ? capacity - 64 * 1024 : 0;
    }
    esp_vision_libs_model_config_t config = {
        .backend = backend,
        .weights = {.kind = ESP_VISION_LIBS_MEMORY_BORROW, .data = owner->assets[0], .size_bytes = owner->asset_sizes[0]},
        .arena_limit_bytes = capacity,
    };
    py_libs_check(esp_vision_libs_model_load(owner->context, &config, &owner->model));
}

void py_libs_owner_active(const py_libs_owner_t *owner)
{
    if (!owner || (!owner->model && !owner->tracker)) {
        mp_raise_msg(&mp_type_RuntimeError, MP_ERROR_TEXT("Model is deinitialized"));
    }
}

void py_libs_models_reset(void)
{
    py_libs_owner_t *owner = owners;
    while (owner) {
        py_libs_owner_t *next = owner->next;
        esp_vision_libs_status_t status = py_libs_owner_close(&owner);
        if (status != ESP_VISION_LIBS_OK) {
            ESP_LOGE("vision", "Model reset cleanup failed (%d)", (int)status);
        }
        owner = next;
    }
}
