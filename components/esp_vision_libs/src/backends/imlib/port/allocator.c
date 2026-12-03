/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_image.h"
#include "evl_imlib_platform.h"
#include "fb_alloc.h"
#include "umm_malloc.h"
#include <stdalign.h>
#include <stdlib.h>
#include <string.h>

typedef struct native_heap {
    struct native_heap *next, *previous;
    size_t size, sequence;
    evl_pool_t pool;
    bool umm;
    max_align_t alignment;
} native_heap_t;
typedef struct native_scratch {
    struct native_scratch *previous;
    evl_workspace_mark_t mark;
    void *data;
    bool marker, permanent;
} native_scratch_t;
enum { SCRATCH_ALIGNMENT = 32, SCRATCH_PADDING = SCRATCH_ALIGNMENT - 1 };
typedef struct {
    evl_imlib_scope_t *scope;
    esp_vision_libs_context_t context;
    native_heap_t *heap;
    size_t heap_sequence, umm_mark;
    uint64_t last_yield_us;
    native_scratch_t *scratch;
    evl_imlib_callback_t callback;
    void *user;
    void *growing_data, *growing_user;
    evl_native_grow_fn grow;
} native_state_t;
/* Protected by evl_imlib_execute's global lock. Cleanup clears it before the
 * lock is released, including after an allocation error's native longjmp. */
static native_state_t *active;

void evl_native_fail(esp_vision_libs_status_t error)
{
    if (!active) {
        abort();
    }
    evl_imlib_fail(active->scope, error);
}
static void cleanup(void *arg)
{
    native_state_t *state = arg;
    while (state->heap) {
        native_heap_t *block = state->heap;
        state->heap = block->next;
        evl_free(state->context, block);
    }
    active = NULL;
}
static esp_vision_libs_status_t enter(evl_imlib_scope_t *scope, void *arg)
{
    native_state_t *state = arg;
    state->scope = scope;
    state->context = evl_imlib_context(scope);
    state->last_yield_us = evl_port_now_us();
    active = state;
    evl_imlib_set_cleanup(scope, cleanup, state);
    return state->callback(scope, state->user);
}
esp_vision_libs_status_t evl_native_execute(esp_vision_libs_context_t context, evl_imlib_callback_t callback, void *user)
{
    native_state_t state = {.callback = callback, .user = user};
    return evl_imlib_execute(context, enter, &state);
}
void *evl_native_pause(void)
{
    native_state_t *state = active;
    active = NULL;
    evl_imlib_unlock();
    return state;
}

void evl_native_resume(void *state)
{
    while (!evl_imlib_try_lock()) {
        evl_port_yield();
    }
    active = state;
}

esp_vision_libs_status_t evl_native_execute_temporary(size_t workspace_bytes, bool prefer_internal,
                                                      evl_imlib_callback_t callback, void *user)
{
    esp_vision_libs_context_config_t config = {
        .workspace_internal_bytes = prefer_internal ? workspace_bytes : 0,
        .workspace_psram_bytes = prefer_internal ? 0 : workspace_bytes,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
        .allow_psram_fallback_to_internal = true,
    };
    esp_vision_libs_context_t context = NULL;
    esp_vision_libs_status_t status = esp_vision_libs_context_create(&config, &context);
    if (status == ESP_VISION_LIBS_NO_MEMORY && prefer_internal) {
        config.workspace_internal_bytes = 0;
        config.workspace_psram_bytes = workspace_bytes;
        status = esp_vision_libs_context_create(&config, &context);
    }
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    status = evl_native_execute(context, callback, user);
    esp_vision_libs_status_t cleanup_status = esp_vision_libs_context_destroy(&context);
    return status == ESP_VISION_LIBS_OK ? cleanup_status : status;
}
static void *heap_alloc(size_t size, evl_pool_t pool)
{
    if (!active || size > SIZE_MAX - sizeof(native_heap_t)) {
        evl_native_fail(ESP_VISION_LIBS_NO_MEMORY);
    }
    native_heap_t *block = NULL;
    esp_vision_libs_status_t status = evl_alloc(active->context, pool,
                                                sizeof(*block) + (size ? size : 1), alignof(max_align_t), false, (void **)&block);
    if (status != ESP_VISION_LIBS_OK) {
        evl_native_fail(status);
    }
    block->next = active->heap;
    block->previous = NULL;
    block->size = size;
    block->pool = pool;
    block->umm = false;
    block->sequence = ++active->heap_sequence;
    if (block->next) {
        block->next->previous = block;
    }
    active->heap = block;
    return block + 1;
}
void *evl_native_malloc(size_t size)
{
    return heap_alloc(size, EVL_POOL_INTERNAL);
}
void *evl_native_malloc0(size_t size)
{
    void *p = evl_native_malloc(size);
    memset(p, 0, size);
    return p;
}
void evl_native_free(void *pointer)
{
    if (!pointer) {
        return;
    }
    if (!active) {
        abort();
    }
    native_heap_t *block = active->heap;
    while (block && (void *)(block + 1) != pointer) {
        block = block->next;
    }
    if (!block) {
        evl_native_fail(ESP_VISION_LIBS_BACKEND_ERROR);
    }
    if (block->previous) {
        block->previous->next = block->next;
    } else {
        active->heap = block->next;
    }
    if (block->next) {
        block->next->previous = block->previous;
    }
    evl_free(active->context, block);
}
void *evl_native_realloc(void *pointer, size_t size)
{
    if (!pointer) {
        return evl_native_malloc(size);
    }
    if (!size) {
        evl_native_free(pointer);
        return NULL;
    }
    native_heap_t *block = active ? active->heap : NULL;
    while (block && (void *)(block + 1) != pointer) {
        block = block->next;
    }
    if (!block) {
        evl_native_fail(ESP_VISION_LIBS_BACKEND_ERROR);
    }
    void *p = heap_alloc(size, block->pool);
    ((native_heap_t *)p - 1)->umm = block->umm;
    memcpy(p, pointer, size < block->size ? size : block->size);
    evl_native_free(pointer);
    return p;
}
void *evl_native_realloc_capacity(void *pointer, size_t *capacity)
{
    if (active && active->grow && pointer == active->growing_data) {
        void *data = NULL;
        esp_vision_libs_status_t status = active->grow(active->growing_user, *capacity, &data, capacity);
        if (status != ESP_VISION_LIBS_OK) {
            evl_native_fail(status);
        }
        active->growing_data = data;
        return data;
    }
    return evl_native_realloc(pointer, *capacity);
}
void evl_native_growing_buffer(void *data, evl_native_grow_fn grow, void *user)
{
    active->growing_data = data;
    active->grow = grow;
    active->growing_user = user;
}
uint32_t evl_native_ticks_ms(void)
{
    return evl_port_now_us() / 1000;
}
uint32_t evl_native_ticks_us(void)
{
    return evl_port_now_us();
}
void evl_native_poll(void)
{
    /* Algorithms may poll per pixel or row. Yield after actual elapsed work,
     * not once per poll, so image dimensions do not impose scheduler delays. */
    if (active && evl_port_now_us() - active->last_yield_us >= UINT64_C(10000)) {
        evl_port_yield();
        active->last_yield_us = evl_port_now_us();
    }
}

static size_t scratch_available(evl_pool_t pool)
{
    return active ? evl_workspace_available(active->context, pool, SCRATCH_ALIGNMENT) : 0;
}

bool evl_native_scratch_bound(size_t payload_bytes, size_t *workspace_bytes)
{
    /* The allocation aligns both the scratch node and its payload. */
    const size_t overhead = sizeof(native_scratch_t) + 2 * SCRATCH_PADDING;
    if (payload_bytes > SIZE_MAX - overhead) {
        return false;
    }
    *workspace_bytes = payload_bytes + overhead;
    return true;
}

static evl_pool_t scratch_pool(int hints)
{
    /* CPU scratch hints select among configured workspaces. They do not
     * require internal RAM or permit switching pools after exhaustion. */
    if ((hints & FB_ALLOC_PREFER_INTERNAL) && active &&
            evl_workspace_reserved(active->context, EVL_POOL_INTERNAL)) {
        return EVL_POOL_INTERNAL;
    }
    return active && evl_workspace_reserved(active->context, EVL_POOL_PSRAM) ? EVL_POOL_PSRAM : EVL_POOL_INTERNAL;
}
static void *scratch_alloc(size_t size, int hints, bool marker)
{
    if (!active || size > SIZE_MAX - sizeof(native_scratch_t) - SCRATCH_PADDING) {
        evl_native_fail(ESP_VISION_LIBS_NO_MEMORY);
    }
    evl_workspace_mark_t mark = evl_workspace_mark(active->context);
    native_scratch_t *node = NULL;
    esp_vision_libs_status_t status = evl_imlib_alloc(active->scope, scratch_pool(hints),
                                                      sizeof(*node) + SCRATCH_PADDING + size, SCRATCH_ALIGNMENT, (void **)&node);
    if (status != ESP_VISION_LIBS_OK) {
        evl_native_fail(status);
    }
    node->previous = active->scratch;
    node->mark = mark;
    node->marker = marker;
    node->permanent = false;
    node->data = (void *)(((uintptr_t)(node + 1) + SCRATCH_PADDING) & ~(uintptr_t)SCRATCH_PADDING);
    active->scratch = node;
    return node->data;
}
char *fb_alloc_sp(void)
{
    return active ? (char *)active->scratch : NULL;
}
void fb_alloc_fail(void)
{
    evl_native_fail(ESP_VISION_LIBS_NO_MEMORY);
}
void fb_alloc_init0(void) { }
uint32_t fb_avail(void)
{
    size_t available = scratch_available(scratch_pool(0));
    size_t overhead = sizeof(native_scratch_t) + SCRATCH_PADDING;
    available = available > overhead ? available - overhead : 0;
    return available > UINT32_MAX ? UINT32_MAX : available;
}
void *fb_alloc(uint32_t size, int hints)
{
    return scratch_alloc(size, hints, false);
}
void *fb_alloc0(uint32_t size, int hints)
{
    void *p = fb_alloc(size, hints);
    memset(p, 0, size);
    return p;
}
void *fb_alloc_all(uint32_t *size, int hints)
{
    size_t available = scratch_available(scratch_pool(hints));
    size_t overhead = sizeof(native_scratch_t) + 31;
    if (available <= overhead) {
        evl_native_fail(ESP_VISION_LIBS_NO_MEMORY);
    }
    *size = available - overhead > UINT32_MAX ? UINT32_MAX : available - overhead;
    return fb_alloc(*size, hints);
}
void *fb_alloc0_all(uint32_t *size, int hints)
{
    void *p = fb_alloc_all(size, hints);
    memset(p, 0, *size);
    return p;
}
void fb_free(void)
{
    if (!active || !active->scratch) {
        evl_native_fail(ESP_VISION_LIBS_BACKEND_ERROR);
    }
    native_scratch_t *node = active->scratch;
    evl_workspace_mark_t mark = node->mark;
    active->scratch = node->previous;
    bool marker = node->marker;
    if (evl_workspace_restore(active->context, mark) != ESP_VISION_LIBS_OK) {
        evl_native_fail(ESP_VISION_LIBS_BACKEND_ERROR);
    }
    if (marker) {
        evl_native_free(node);
    }
}
void fb_alloc_mark(void)
{
    /* Marker metadata cannot consume framebuffer bytes: imlib deliberately
     * installs callback markers after lifo_alloc_all uses the entire reserve. */
    native_scratch_t *node = evl_native_malloc(sizeof(*node));
    *node = (native_scratch_t) {
        .previous = active->scratch, .mark = evl_workspace_mark(active->context), .marker = true
    };
    active->scratch = node;
}
void fb_alloc_mark_permanent(void)
{
    if (!active || !active->scratch) {
        evl_native_fail(ESP_VISION_LIBS_BACKEND_ERROR);
    }
    active->scratch->permanent = true;
}
static void free_to_mark(bool permanent)
{
    while (active && active->scratch && (permanent || !active->scratch->permanent)) {
        bool marker = active->scratch->marker;
        fb_free();
        if (marker) {
            break;
        }
    }
}
void fb_alloc_free_till_mark(void)
{
    free_to_mark(false);
}
void fb_alloc_free_till_mark_past_mark_permanent(void)
{
    free_to_mark(true);
}
void fb_free_all(void)
{
    while (active && active->scratch) {
        fb_free();
    }
}
void fb_free_buffer(void *ptr)
{
    if (!active || !active->scratch || active->scratch->data != ptr) {
        evl_native_fail(ESP_VISION_LIBS_BACKEND_ERROR);
    }
    fb_free();
}
void umm_alloc_fail(void)
{
    fb_alloc_fail();
}
static void umm_release_since(size_t sequence)
{
    native_heap_t *block = active ? active->heap : NULL;
    while (block) {
        native_heap_t *next = block->next;
        if (block->umm && block->sequence > sequence) {
            evl_native_free(block + 1);
        }
        block = next;
    }
}
void umm_init_x(size_t size)
{
    /* imlib's legacy arena size is derived from the framebuffer allocator.
     * Native heap allocations instead share the context's hard peak budget. */
    (void)size;
    umm_release_since(0);
    active->umm_mark = active->heap_sequence;
}
void umm_deinit_x(void)
{
    umm_release_since(0);
}
void umm_alloc_mark(void)
{
    if (active) {
        active->umm_mark = active->heap_sequence;
    }
}
void umm_alloc_free_till_mark(void)
{
    if (active) {
        umm_release_since(active->umm_mark);
    }
}
void *umm_malloc(size_t size)
{
    evl_pool_t pool = active && evl_workspace_reserved(active->context, EVL_POOL_PSRAM) ? EVL_POOL_PSRAM : EVL_POOL_INTERNAL;
    void *p = heap_alloc(size, pool);
    ((native_heap_t *)p - 1)->umm = true;
    return p;
}
void *umm_calloc(size_t count, size_t size)
{
    if (size && count > SIZE_MAX / size) {
        fb_alloc_fail();
    }
    void *p = umm_malloc(count * size);
    memset(p, 0, count * size);
    return p;
}
void *umm_realloc(void *p, size_t size)
{
    return p ? evl_native_realloc(p, size) : umm_malloc(size);
}
void umm_free(void *p)
{
    evl_native_free(p);
}
