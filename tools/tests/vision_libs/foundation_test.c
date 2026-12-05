/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs_context.h"
#include "evl_resource.h"
#include "evl_imlib_scope.h"
#include "host_port.h"
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static esp_vision_libs_context_config_t configuration(void)
{
    esp_vision_libs_context_config_t value = {0};
    value.workspace_internal_bytes = 1024;
    value.workspace_psram_bytes = 2048;
    value.persistent_internal_limit = value.total_peak_internal_limit = 16384;
    value.persistent_psram_limit = value.total_peak_psram_limit = 16384;
    return value;
}

static esp_vision_libs_memory_info_t memory(esp_vision_libs_context_t context)
{
    esp_vision_libs_memory_info_t info = {0};
    assert(esp_vision_libs_context_get_memory_info(context, &info) == ESP_VISION_LIBS_OK);
    assert(info.owned_internal_current == test_port_live(EVL_POOL_INTERNAL));
    assert(info.owned_psram_current == test_port_live(EVL_POOL_PSRAM));
    assert(info.owned_internal_peak >= info.owned_internal_current);
    assert(info.owned_psram_peak >= info.owned_psram_current);
    return info;
}

static void context_failures(void)
{
    test_port_reset();
    esp_vision_libs_context_config_t config = configuration();
    esp_vision_libs_context_t context = (esp_vision_libs_context_t)(uintptr_t)1;
    assert(esp_vision_libs_context_create(NULL, &context) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(context == (esp_vision_libs_context_t)(uintptr_t)1 && test_port_blocks() == 0);
    assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(context == (esp_vision_libs_context_t)(uintptr_t)1 && test_port_blocks() == 0);
    context = NULL;
    assert(esp_vision_libs_context_create(NULL, &context) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(context == NULL && test_port_blocks() == 0);
    assert(esp_vision_libs_context_create(&config, NULL) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(esp_vision_libs_context_get_memory_info(NULL, NULL) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(esp_vision_libs_context_destroy(NULL) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(context == NULL);

    esp_vision_libs_context_config_t unchanged = config;
    assert(esp_vision_libs_context_create(&config, (esp_vision_libs_context_t *)&config) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(memcmp(&config, &unchanged, sizeof(config)) == 0);

    config.persistent_internal_limit = 1023;
    assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(context == NULL && test_port_blocks() == 0);
    config = configuration();
    config.total_peak_psram_limit = config.persistent_psram_limit - 1;
    assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(context == NULL);
    memset(&config, 0, sizeof(config));
    assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_NO_MEMORY);
    assert(context == NULL && test_port_blocks() == 0);

    config = configuration();
    config.workspace_internal_bytes = SIZE_MAX;
    config.persistent_internal_limit = config.total_peak_internal_limit = SIZE_MAX;
    assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(context == NULL && test_port_blocks() == 0);

    test_port_reset();
    config = configuration();
    assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_OK);
    const size_t allocations = test_port_calls();
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    void *owned_handle = NULL;
    assert(evl_alloc(context, EVL_POOL_INTERNAL, sizeof(context), _Alignof(esp_vision_libs_context_t), true, &owned_handle) == ESP_VISION_LIBS_OK);
    *(esp_vision_libs_context_t *)owned_handle = context;
    evl_context_leave(context);
    assert(esp_vision_libs_context_destroy((esp_vision_libs_context_t *)owned_handle) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(*(esp_vision_libs_context_t *)owned_handle == context);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(evl_free(context, owned_handle) == ESP_VISION_LIBS_OK);
    evl_context_leave(context);
    assert(allocations >= 3);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK);
    assert(context == NULL);
    for (size_t failed = 1; failed <= allocations; ++failed) {
        test_port_reset();
        test_port_fail_at(failed);
        context = NULL;
        assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_NO_MEMORY);
        assert(context == NULL && test_port_blocks() == 0);
    }
    test_port_reset();
}

static void accounting_and_workspace(void)
{
    esp_vision_libs_context_config_t config = configuration();
    esp_vision_libs_context_t context = NULL;
    assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_OK);
    esp_vision_libs_memory_info_t before = memory(context);
    assert(esp_vision_libs_context_get_memory_info(context, (esp_vision_libs_memory_info_t *)context) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(before.accounting_complete && before.borrowed_asset_bytes == 0 && before.model_arena_bytes == 0);
    assert(before.workspace_internal_reserved >= 1024 && before.workspace_psram_reserved >= 2048);
    assert(before.workspace_internal_high_water == 0 && before.workspace_psram_high_water == 0);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_BUSY);
    esp_vision_libs_memory_info_t busy;
    assert(esp_vision_libs_context_get_memory_info(context, &busy) == ESP_VISION_LIBS_BUSY);
    esp_vision_libs_context_t saved = context;
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_BUSY);
    assert(context == saved);
    evl_workspace_mark_t start = evl_workspace_mark(context);
    void *one = NULL, *two = NULL, *bad = (void *)(uintptr_t)1;
    size_t calls = test_port_calls();
    assert(evl_workspace_alloc(context, EVL_POOL_INTERNAL, 128, 64, &one) == ESP_VISION_LIBS_OK);
    assert(((uintptr_t)one & 63) == 0);
    assert(evl_free(context, one) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    evl_workspace_mark_t invalid_mark = {SIZE_MAX, SIZE_MAX};
    assert(evl_workspace_restore(context, invalid_mark) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(evl_workspace_alloc(context, EVL_POOL_INTERNAL, 4096, 16, &bad) == ESP_VISION_LIBS_NO_MEMORY);
    assert(bad == NULL);
    assert(evl_workspace_restore(context, start) == ESP_VISION_LIBS_OK);
    assert(evl_workspace_alloc(context, EVL_POOL_INTERNAL, 128, 64, &two) == ESP_VISION_LIBS_OK && two == one);
    assert(test_port_calls() == calls);
    assert(evl_workspace_restore(context, start) == ESP_VISION_LIBS_OK);
    assert(evl_alloc(context, EVL_POOL_INTERNAL, SIZE_MAX, 64, false, &bad) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(bad == NULL);
    assert(evl_alloc(context, EVL_POOL_INTERNAL, 16, 3, false, &bad) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(evl_alloc(context, EVL_POOL_INTERNAL, 256, 64, false, &one) == ESP_VISION_LIBS_OK);
    assert(((uintptr_t)one & 63) == 0);
    evl_context_leave(context);
    esp_vision_libs_memory_info_t allocated = memory(context);
    assert(allocated.owned_internal_current >= before.owned_internal_current + 256);
    assert(allocated.workspace_internal_high_water >= 128);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(evl_free(context, one) == ESP_VISION_LIBS_OK);
    assert(evl_context_add_child(context) == ESP_VISION_LIBS_OK);
    evl_context_leave(context);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_BUSY);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(evl_context_remove_child(context) == ESP_VISION_LIBS_OK);
    evl_context_accounting_incomplete(context);
    evl_context_leave(context);
    esp_vision_libs_memory_info_t after = memory(context);
    assert(after.owned_internal_current == before.owned_internal_current);
    assert(after.owned_psram_current == before.owned_psram_current && !after.accounting_complete);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK);
    assert(test_port_blocks() == 0);
    test_port_reset();
}

static void persistent_and_peak_limits(void)
{
    esp_vision_libs_context_config_t config = configuration();
    esp_vision_libs_context_t context = NULL;
    assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_OK);
    const esp_vision_libs_memory_info_t initial = memory(context);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK);
    config.persistent_internal_limit = initial.owned_internal_current + 128;
    config.total_peak_internal_limit = initial.owned_internal_current + 2048;
    assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_OK);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    void *temporary = NULL, *persistent = NULL;
    assert(evl_alloc(context, EVL_POOL_INTERNAL, 512, 16, true, &persistent) == ESP_VISION_LIBS_NO_MEMORY);
    assert(persistent == NULL);
    assert(evl_alloc(context, EVL_POOL_INTERNAL, 512, 16, false, &temporary) == ESP_VISION_LIBS_OK);
    evl_context_leave(context);
    const esp_vision_libs_memory_info_t with_temporary = memory(context);
    assert(with_temporary.owned_internal_current > config.persistent_internal_limit);
    assert(with_temporary.owned_internal_current <= config.total_peak_internal_limit);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    uint8_t foreign = 0;
    assert(evl_free(context, &foreign) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    assert(evl_free(context, temporary) == ESP_VISION_LIBS_OK);
    evl_context_leave(context);
    const esp_vision_libs_memory_info_t released = memory(context);
    assert(released.owned_internal_current == initial.owned_internal_current);
    assert(released.owned_internal_peak == with_temporary.owned_internal_peak);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK);
    test_port_reset();
}

static void fallback_and_budgets(void)
{
    esp_vision_libs_context_config_t config = configuration();
    esp_vision_libs_context_t context = NULL;
    test_port_disable_pool(EVL_POOL_PSRAM, true);
    assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_NO_MEMORY);
    assert(context == NULL && test_port_blocks() == 0);
    config.allow_psram_fallback_to_internal = true;
    assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_OK);
    esp_vision_libs_memory_info_t info = memory(context);
    assert(info.owned_psram_current == 0 && info.workspace_psram_reserved == 0);
    assert(info.workspace_internal_reserved >= 3072);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK);
    config.persistent_internal_limit = config.total_peak_internal_limit = 3072;
    assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_NO_MEMORY);
    assert(context == NULL && test_port_blocks() == 0);
    test_port_reset();

    config = configuration();
    config.workspace_psram_bytes = 0;
    config.persistent_psram_limit = config.total_peak_psram_limit = 0;
    assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_OK);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    void *out = NULL;
    assert(evl_alloc(context, EVL_POOL_PSRAM, 1, 1, false, &out) == ESP_VISION_LIBS_NO_MEMORY);
    assert(out == NULL);
    assert(evl_alloc(context, EVL_POOL_INTERNAL, config.total_peak_internal_limit, 16, false, &out) == ESP_VISION_LIBS_NO_MEMORY);
    evl_context_leave(context);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK);
    test_port_reset();
}

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    bool entered, release;
    esp_vision_libs_context_t context;
    esp_vision_libs_status_t status;
} pending_t;

static esp_vision_libs_status_t holding(evl_imlib_scope_t *scope, void *user)
{
    pending_t *pending = user;
    void *scratch = NULL;
    assert(evl_imlib_alloc(scope, EVL_POOL_INTERNAL, 128, 16, &scratch) == ESP_VISION_LIBS_OK);
    pthread_mutex_lock(&pending->lock);
    pending->entered = true;
    pthread_cond_signal(&pending->changed);
    while (!pending->release) {
        pthread_cond_wait(&pending->changed, &pending->lock);
    }
    pthread_mutex_unlock(&pending->lock);
    return ESP_VISION_LIBS_OK;
}

static void *run_holding(void *user)
{
    pending_t *pending = user;
    pending->status = evl_imlib_execute(pending->context, holding, pending);
    return NULL;
}

static esp_vision_libs_status_t empty(evl_imlib_scope_t *scope, void *user)
{
    (void)scope;
    (void)user;
    return ESP_VISION_LIBS_OK;
}

static esp_vision_libs_status_t abort_scratch(evl_imlib_scope_t *scope, void *user)
{
    esp_vision_libs_context_t context = user;
    void *scratch = NULL;
    assert(evl_imlib_alloc(scope, EVL_POOL_INTERNAL, 256, 32, &scratch) == ESP_VISION_LIBS_OK);
    assert(evl_imlib_execute(context, empty, NULL) == ESP_VISION_LIBS_BUSY);
    evl_imlib_fail(scope, ESP_VISION_LIBS_CALLBACK_ERROR);
    assert(false);
    return ESP_VISION_LIBS_OK;
}

static void concurrent_scopes(void)
{
    esp_vision_libs_context_config_t config = configuration();
    esp_vision_libs_context_t first = NULL, second = NULL;
    assert(esp_vision_libs_context_create(&config, &first) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_context_create(&config, &second) == ESP_VISION_LIBS_OK);
    pending_t pending = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, false, false, first, ESP_VISION_LIBS_BACKEND_ERROR};
    pthread_t thread;
    assert(pthread_create(&thread, NULL, run_holding, &pending) == 0);
    pthread_mutex_lock(&pending.lock);
    while (!pending.entered) {
        pthread_cond_wait(&pending.changed, &pending.lock);
    }
    esp_vision_libs_memory_info_t info;
    assert(esp_vision_libs_context_get_memory_info(first, &info) == ESP_VISION_LIBS_BUSY);
    assert(esp_vision_libs_context_destroy(&first) == ESP_VISION_LIBS_BUSY);
    assert(evl_imlib_execute(second, empty, NULL) == ESP_VISION_LIBS_BUSY);
    assert(esp_vision_libs_context_get_memory_info(second, &info) == ESP_VISION_LIBS_OK);
    pending.release = true;
    pthread_cond_signal(&pending.changed);
    pthread_mutex_unlock(&pending.lock);
    assert(pthread_join(thread, NULL) == 0 && pending.status == ESP_VISION_LIBS_OK);
    pthread_cond_destroy(&pending.changed);
    pthread_mutex_destroy(&pending.lock);
    for (int i = 0; i < 100; ++i) {
        assert(evl_imlib_execute(first, abort_scratch, first) == ESP_VISION_LIBS_CALLBACK_ERROR);
        assert(evl_imlib_execute(first, empty, NULL) == ESP_VISION_LIBS_OK);
        assert(evl_imlib_execute(second, empty, NULL) == ESP_VISION_LIBS_OK);
    }
    assert(evl_context_enter(first) == ESP_VISION_LIBS_OK);
    evl_workspace_mark_t mark = evl_workspace_mark(first);
    assert(mark.internal_used == 0 && mark.psram_used == 0);
    evl_context_leave(first);
    assert(esp_vision_libs_context_destroy(&first) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_context_destroy(&second) == ESP_VISION_LIBS_OK);
    assert(test_port_blocks() == 0);
    test_port_reset();
}

int main(void)
{
    context_failures();
    accounting_and_workspace();
    fallback_and_budgets();
    persistent_and_peak_limits();
    concurrent_scopes();
    puts("VISION_LIBS_FOUNDATION_TEST_PASS");
    return 0;
}
