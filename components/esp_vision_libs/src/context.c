/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_resource.h"
#include <stdalign.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

#if defined(CONFIG_IDF_TARGET_ESP32S3) && (CONFIG_ESP_VISION_LIBS_S3_MEDIAN_PIE || CONFIG_ESP_VISION_LIBS_S3_MORPHOLOGY_PIE)
#define EVL_S3_VECTOR_WORKSPACE 1
#endif

typedef struct evl_block {
    struct evl_block *next;
    void *data;
    size_t charged;
#ifdef EVL_S3_VECTOR_WORKSPACE
    // Keep the header to 16 bytes on S3 so aligning scratch rows fits the original budget.
    uint8_t pool;
#else
    evl_pool_t pool;
#endif
    bool persistent;
    bool workspace;
} evl_block_t;

typedef struct {
    unsigned char *data;
    size_t capacity;
    size_t used;
    evl_pool_t pool;
} evl_workspace_t;

struct esp_vision_libs_context {
    atomic_bool busy;
    esp_vision_libs_context_config_t config;
    esp_vision_libs_memory_info_t memory;
    size_t persistent[2];
    size_t children;
    evl_block_t *blocks;
    /* Indexed by the requested pool; pool records the actual allocation. */
    evl_workspace_t workspace[2];
};

_Static_assert(alignof(struct esp_vision_libs_context) <= alignof(max_align_t), "port allocation alignment");

static bool valid_pool(evl_pool_t pool)
{
    return pool == EVL_POOL_INTERNAL || pool == EVL_POOL_PSRAM;
}

static bool overlaps(const void *a, size_t a_size, const void *b, size_t b_size)
{
    const uintptr_t a_address = (uintptr_t)a;
    const uintptr_t b_address = (uintptr_t)b;
    return a_address <= b_address ? b_address - a_address < a_size : a_address - b_address < b_size;
}

bool evl_context_overlaps_self(esp_vision_libs_context_t context, const void *data, size_t size)
{
    return context && size && overlaps(context, sizeof(*context), data, size);
}

bool evl_context_overlaps(esp_vision_libs_context_t context, const void *data, size_t size)
{
    if (!size) {
        return false;
    }
    if (evl_context_overlaps_self(context, data, size)) {
        return true;
    }
    for (const evl_block_t *block = context->blocks; block; block = block->next) {
        if (overlaps(block, block->charged, data, size)) {
            return true;
        }
    }
    return false;
}

static bool block_size(size_t size, size_t alignment, size_t *charged)
{
    if (!size || !alignment || (alignment & (alignment - 1)) || alignment - 1 > SIZE_MAX - sizeof(evl_block_t)) {
        return false;
    }
    const size_t overhead = sizeof(evl_block_t) + alignment - 1;
    if (size > SIZE_MAX - overhead) {
        return false;
    }
    *charged = size + overhead;
    return true;
}

#ifdef EVL_S3_VECTOR_WORKSPACE
// The port returns at least max_align_t alignment. With a 16-byte header,
// the S3 payload needs at most 8 bytes of padding (24 bytes total vs 27).
#define EVL_WORKSPACE_ALIGNMENT 16
_Static_assert(EVL_POOL_INTERNAL == 0 && EVL_POOL_PSRAM == 1, "pool tags fit in one byte");
_Static_assert(sizeof(evl_block_t) % 16 == 0 && 16 % alignof(max_align_t) == 0, "workspace layout");

static bool workspace_size(size_t capacity, size_t *charge)
{
    const size_t overhead = sizeof(evl_block_t) + EVL_WORKSPACE_ALIGNMENT - alignof(max_align_t);
    if (capacity > SIZE_MAX - overhead) {
        return false;
    }
    *charge = capacity + overhead;
    return true;
}
#else
#define EVL_WORKSPACE_ALIGNMENT alignof(max_align_t)
static bool workspace_size(size_t capacity, size_t *charge)
{
    return block_size(capacity, EVL_WORKSPACE_ALIGNMENT, charge);
}
#endif

static size_t *current(esp_vision_libs_context_t context, evl_pool_t pool)
{
    return pool == EVL_POOL_INTERNAL ? &context->memory.owned_internal_current : &context->memory.owned_psram_current;
}

static size_t *peak(esp_vision_libs_context_t context, evl_pool_t pool)
{
    return pool == EVL_POOL_INTERNAL ? &context->memory.owned_internal_peak : &context->memory.owned_psram_peak;
}

static bool budget_allows(esp_vision_libs_context_t context, evl_pool_t pool, size_t charge, bool persistent)
{
    const size_t total_limit = pool == EVL_POOL_INTERNAL ? context->config.total_peak_internal_limit : context->config.total_peak_psram_limit;
    const size_t persistent_limit = pool == EVL_POOL_INTERNAL ? context->config.persistent_internal_limit : context->config.persistent_psram_limit;
    const size_t used = *current(context, pool);
    return used <= total_limit && charge <= total_limit - used &&
           (!persistent || (context->persistent[pool] <= persistent_limit && charge <= persistent_limit - context->persistent[pool]));
}

static evl_block_t *allocate_pool(esp_vision_libs_context_t context, evl_pool_t pool,
                                  size_t charge, size_t alignment, bool persistent, bool workspace)
{
    if (!budget_allows(context, pool, charge, persistent)) {
        return NULL;
    }
    evl_block_t *block = evl_port_alloc(charge, pool);
    if (!block) {
        return NULL;
    }
    const uintptr_t payload = (uintptr_t)(block + 1);
    const size_t padding = (size_t)(-payload) & (alignment - 1);
    block->data = (unsigned char *)(block + 1) + padding;
    block->charged = charge;
    block->pool = pool;
    block->persistent = persistent;
    block->workspace = workspace;
    block->next = context->blocks;
    context->blocks = block;
    *current(context, pool) += charge;
    if (*current(context, pool) > *peak(context, pool)) {
        *peak(context, pool) = *current(context, pool);
    }
    if (persistent) {
        context->persistent[pool] += charge;
    }
    return block;
}

static evl_block_t *allocate_block(esp_vision_libs_context_t context, evl_pool_t pool,
                                   size_t charge, size_t alignment, bool persistent, bool workspace)
{
    evl_block_t *block = allocate_pool(context, pool, charge, alignment, persistent, workspace);
    if (!block && pool == EVL_POOL_PSRAM && context->config.allow_psram_fallback_to_internal) {
        block = allocate_pool(context, EVL_POOL_INTERNAL, charge, alignment, persistent, workspace);
    }
    return block;
}

static bool reserve_workspace(esp_vision_libs_context_t context, evl_pool_t pool, size_t capacity, size_t charge)
{
    evl_block_t *block = allocate_block(context, pool, charge, EVL_WORKSPACE_ALIGNMENT, true, true);
    if (!block) {
        return false;
    }
    context->workspace[pool].data = block->data;
    context->workspace[pool].capacity = capacity;
    context->workspace[pool].pool = block->pool;
    if (block->pool == EVL_POOL_INTERNAL) {
        context->memory.workspace_internal_reserved += capacity;
    } else {
        context->memory.workspace_psram_reserved += capacity;
    }
    return true;
}

static void release_block(esp_vision_libs_context_t context, evl_block_t *block)
{
    *current(context, block->pool) -= block->charged;
    if (block->persistent) {
        context->persistent[block->pool] -= block->charged;
    }
    evl_port_free(block);
}

static void release_context(esp_vision_libs_context_t context)
{
    while (context->blocks) {
        evl_block_t *block = context->blocks;
        context->blocks = block->next;
        release_block(context, block);
    }
    evl_port_free(context);
}

esp_vision_libs_status_t esp_vision_libs_context_create(const esp_vision_libs_context_config_t *config,
                                                        esp_vision_libs_context_t *out)
{
    if (!out || (config && overlaps(config, sizeof(*config), out, sizeof(*out))) || *out) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!config || config->workspace_internal_bytes > config->persistent_internal_limit ||
            config->persistent_internal_limit > config->total_peak_internal_limit ||
            config->workspace_psram_bytes > config->persistent_psram_limit ||
            config->persistent_psram_limit > config->total_peak_psram_limit) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const size_t capacities[2] = { config->workspace_internal_bytes, config->workspace_psram_bytes };
    size_t charges[2] = { 0, 0 };
    for (size_t i = 0; i < 2; ++i) {
        if (capacities[i] && !workspace_size(capacities[i], &charges[i])) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    if (sizeof(struct esp_vision_libs_context) > config->persistent_internal_limit) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    esp_vision_libs_context_t context = evl_port_alloc(sizeof(*context), EVL_POOL_INTERNAL);
    if (!context) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    memset(context, 0, sizeof(*context));
    atomic_init(&context->busy, false);
    context->config = *config;
    context->memory.owned_internal_current = sizeof(*context);
    context->memory.owned_internal_peak = sizeof(*context);
    context->memory.accounting_complete = true;
    context->persistent[EVL_POOL_INTERNAL] = sizeof(*context);
    for (size_t i = 0; i < 2; ++i) {
        context->workspace[i].pool = (evl_pool_t)i;
        if (!capacities[i]) {
            continue;
        }
        if (!reserve_workspace(context, (evl_pool_t)i, capacities[i], charges[i])) {
            release_context(context);
            return ESP_VISION_LIBS_NO_MEMORY;
        }
    }
    *out = context;
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t evl_context_enter(esp_vision_libs_context_t context)
{
    if (!context) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    bool expected = false;
    return atomic_compare_exchange_strong_explicit(&context->busy, &expected, true, memory_order_acquire, memory_order_relaxed) ?
           ESP_VISION_LIBS_OK : ESP_VISION_LIBS_BUSY;
}

void evl_context_leave(esp_vision_libs_context_t context)
{
    atomic_store_explicit(&context->busy, false, memory_order_release);
}

esp_vision_libs_status_t esp_vision_libs_context_get_memory_info(esp_vision_libs_context_t context,
                                                                 esp_vision_libs_memory_info_t *out)
{
    if (!context || !out || overlaps(context, sizeof(*context), out, sizeof(*out))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const esp_vision_libs_status_t status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    *out = context->memory;
    evl_context_leave(context);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_libs_context_destroy(esp_vision_libs_context_t *handle)
{
    if (!handle || !*handle) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_context_t context = *handle;
    if (overlaps(handle, sizeof(*handle), context, sizeof(*context))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const esp_vision_libs_status_t status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_context_overlaps(context, handle, sizeof(*handle))) {
        evl_context_leave(context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (context->children) {
        evl_context_leave(context);
        return ESP_VISION_LIBS_BUSY;
    }
    /* Destruction's lifetime is synchronized by the caller. Keep the lock held
     * until memory is released, preventing a false usable interval. */
    *handle = NULL;
    release_context(context);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t evl_context_add_child(esp_vision_libs_context_t context)
{
    if (!context || !atomic_load_explicit(&context->busy, memory_order_relaxed)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (context->children == SIZE_MAX) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    ++context->children;
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t evl_context_remove_child(esp_vision_libs_context_t context)
{
    if (!context || !atomic_load_explicit(&context->busy, memory_order_relaxed) || !context->children) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    --context->children;
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t evl_alloc(esp_vision_libs_context_t context, evl_pool_t pool,
                                   size_t size, size_t alignment, bool persistent, void **output)
{
    if (!output) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *output = NULL;
    size_t charge;
    if (!context || !valid_pool(pool) || !block_size(size, alignment, &charge) ||
            !atomic_load_explicit(&context->busy, memory_order_relaxed)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    evl_block_t *block = allocate_block(context, pool, charge, alignment, persistent, false);
    if (!block) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    *output = block->data;
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t evl_free(esp_vision_libs_context_t context, void *pointer)
{
    if (!context || !pointer || !atomic_load_explicit(&context->busy, memory_order_relaxed)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    evl_block_t **link = &context->blocks;
    while (*link && (*link)->data != pointer) {
        link = &(*link)->next;
    }
    if (!*link || (*link)->workspace) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    evl_block_t *block = *link;
    *link = block->next;
    release_block(context, block);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t evl_allocation_info(esp_vision_libs_context_t context,
                                             const void *pointer, size_t *charged, evl_pool_t *actual_pool)
{
    if (!context || !pointer || !charged || !actual_pool ||
            !atomic_load_explicit(&context->busy, memory_order_relaxed)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    for (evl_block_t *block = context->blocks; block; block = block->next) {
        if (block->data == pointer) {
            *charged = block->charged;
            *actual_pool = block->pool;
            return ESP_VISION_LIBS_OK;
        }
    }
    return ESP_VISION_LIBS_INVALID_ARGUMENT;
}

esp_vision_libs_status_t evl_context_model_bytes_add(esp_vision_libs_context_t context,
                                                     size_t arena_bytes, size_t borrowed_bytes)
{
    if (!context || !atomic_load_explicit(&context->busy, memory_order_relaxed) ||
            arena_bytes > SIZE_MAX - context->memory.model_arena_bytes ||
            borrowed_bytes > SIZE_MAX - context->memory.borrowed_asset_bytes) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    context->memory.model_arena_bytes += arena_bytes;
    context->memory.borrowed_asset_bytes += borrowed_bytes;
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t evl_context_model_bytes_remove(esp_vision_libs_context_t context,
                                                        size_t arena_bytes, size_t borrowed_bytes)
{
    if (!context || !atomic_load_explicit(&context->busy, memory_order_relaxed) ||
            arena_bytes > context->memory.model_arena_bytes ||
            borrowed_bytes > context->memory.borrowed_asset_bytes) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    context->memory.model_arena_bytes -= arena_bytes;
    context->memory.borrowed_asset_bytes -= borrowed_bytes;
    return ESP_VISION_LIBS_OK;
}

static size_t workspace_available(const evl_workspace_t *workspace, size_t alignment)
{
    if (!workspace->data) {
        return 0;
    }
    const uintptr_t address = (uintptr_t)(workspace->data + workspace->used);
    const size_t padding = (size_t)(-address) & (alignment - 1);
    const size_t available = workspace->capacity - workspace->used;
    return padding <= available ? available - padding : 0;
}

size_t evl_workspace_reserved(esp_vision_libs_context_t context, evl_pool_t pool)
{
    if (!context || !valid_pool(pool) || !atomic_load_explicit(&context->busy, memory_order_relaxed)) {
        return 0;
    }
    return context->workspace[pool].capacity;
}

esp_vision_libs_status_t evl_workspace_reserve_empty(esp_vision_libs_context_t context, evl_pool_t pool, size_t capacity)
{
    size_t charge;
    if (!context || !valid_pool(pool) || !capacity || !workspace_size(capacity, &charge) ||
            !atomic_load_explicit(&context->busy, memory_order_relaxed) || context->workspace[pool].data) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return reserve_workspace(context, pool, capacity, charge) ? ESP_VISION_LIBS_OK : ESP_VISION_LIBS_NO_MEMORY;
}

size_t evl_workspace_available(esp_vision_libs_context_t context, evl_pool_t pool, size_t alignment)
{
    if (!context || !valid_pool(pool) || !alignment || (alignment & (alignment - 1)) ||
            !atomic_load_explicit(&context->busy, memory_order_relaxed)) {
        return 0;
    }
    size_t available = workspace_available(&context->workspace[pool], alignment);
    if (pool == EVL_POOL_PSRAM && context->config.allow_psram_fallback_to_internal) {
        const size_t fallback = workspace_available(&context->workspace[EVL_POOL_INTERNAL], alignment);
        if (fallback > available) {
            available = fallback;
        }
    }
    return available;
}

void evl_context_accounting_incomplete(esp_vision_libs_context_t context)
{
    context->memory.accounting_complete = false;
}

static void *workspace_allocate(evl_workspace_t *workspace, size_t size, size_t alignment)
{
    if (!workspace->data) {
        return NULL;
    }
    const uintptr_t address = (uintptr_t)(workspace->data + workspace->used);
    const size_t padding = (size_t)(-address) & (alignment - 1);
    const size_t available = workspace->capacity - workspace->used;
    if (padding > available || size > available - padding) {
        return NULL;
    }
    workspace->used += padding;
    void *result = workspace->data + workspace->used;
    workspace->used += size;
    return result;
}

static void update_workspace_high_water(esp_vision_libs_context_t context)
{
    size_t used[2] = { 0, 0 };
    for (size_t i = 0; i < 2; ++i) {
        used[context->workspace[i].pool] += context->workspace[i].used;
    }
    if (used[EVL_POOL_INTERNAL] > context->memory.workspace_internal_high_water) {
        context->memory.workspace_internal_high_water = used[EVL_POOL_INTERNAL];
    }
    if (used[EVL_POOL_PSRAM] > context->memory.workspace_psram_high_water) {
        context->memory.workspace_psram_high_water = used[EVL_POOL_PSRAM];
    }
}

esp_vision_libs_status_t evl_workspace_alloc(esp_vision_libs_context_t context,
                                             evl_pool_t pool, size_t size, size_t alignment, void **output)
{
    if (!output) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *output = NULL;
    if (!context || !valid_pool(pool) || !size || !alignment || (alignment & (alignment - 1)) ||
            size > SIZE_MAX - (alignment - 1) || !atomic_load_explicit(&context->busy, memory_order_relaxed)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    void *pointer = workspace_allocate(&context->workspace[pool], size, alignment);
    if (!pointer && pool == EVL_POOL_PSRAM && context->config.allow_psram_fallback_to_internal) {
        pointer = workspace_allocate(&context->workspace[EVL_POOL_INTERNAL], size, alignment);
    }
    if (!pointer) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    update_workspace_high_water(context);
    *output = pointer;
    return ESP_VISION_LIBS_OK;
}

evl_workspace_mark_t evl_workspace_mark(esp_vision_libs_context_t context)
{
    const evl_workspace_mark_t mark = { context->workspace[0].used, context->workspace[1].used };
    return mark;
}

esp_vision_libs_status_t evl_workspace_restore(esp_vision_libs_context_t context, evl_workspace_mark_t mark)
{
    if (!context || !atomic_load_explicit(&context->busy, memory_order_relaxed) ||
            mark.internal_used > context->workspace[0].used || mark.psram_used > context->workspace[1].used) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    context->workspace[0].used = mark.internal_used;
    context->workspace[1].used = mark.psram_used;
    return ESP_VISION_LIBS_OK;
}
