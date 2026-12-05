/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_RESOURCE_H
#define EVL_RESOURCE_H
#include "esp_vision_libs_context.h"
#include "evl_port.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Private operations require the context lock, except enter/leave and the
 * public resource APIs. Callers synchronize context destruction externally. */
esp_vision_libs_status_t evl_context_enter(esp_vision_libs_context_t context);
void evl_context_leave(esp_vision_libs_context_t context);
esp_vision_libs_status_t evl_context_add_child(esp_vision_libs_context_t context);
esp_vision_libs_status_t evl_context_remove_child(esp_vision_libs_context_t context);
/* The context object's extent is immutable and may be checked before locking.
 * Allocation-list checks still require the context guard. */
bool evl_context_overlaps_self(esp_vision_libs_context_t context, const void *data, size_t size);
bool evl_context_overlaps(esp_vision_libs_context_t context, const void *data, size_t size);
esp_vision_libs_status_t evl_alloc(esp_vision_libs_context_t context, evl_pool_t pool,
                                   size_t size, size_t alignment, bool persistent, void **output);
esp_vision_libs_status_t evl_free(esp_vision_libs_context_t context, void *pointer);
void evl_context_accounting_incomplete(esp_vision_libs_context_t context);

typedef struct {
    size_t internal_used, psram_used;
} evl_workspace_mark_t;
esp_vision_libs_status_t evl_workspace_alloc(esp_vision_libs_context_t context,
                                             evl_pool_t pool, size_t size, size_t alignment, void **output);
evl_workspace_mark_t evl_workspace_mark(esp_vision_libs_context_t context);
esp_vision_libs_status_t evl_workspace_restore(esp_vision_libs_context_t context, evl_workspace_mark_t mark);

size_t evl_workspace_reserved(esp_vision_libs_context_t context, evl_pool_t pool);
esp_vision_libs_status_t evl_workspace_reserve_empty(esp_vision_libs_context_t context, evl_pool_t pool, size_t capacity);
size_t evl_workspace_available(esp_vision_libs_context_t context, evl_pool_t pool, size_t alignment);
esp_vision_libs_status_t evl_allocation_info(esp_vision_libs_context_t context, const void *pointer, size_t *charged, evl_pool_t *actual_pool);
esp_vision_libs_status_t evl_context_model_bytes_add(esp_vision_libs_context_t context, size_t arena_bytes, size_t borrowed_bytes);
esp_vision_libs_status_t evl_context_model_bytes_remove(esp_vision_libs_context_t context, size_t arena_bytes, size_t borrowed_bytes);

#ifdef __cplusplus
}
#endif
#endif
