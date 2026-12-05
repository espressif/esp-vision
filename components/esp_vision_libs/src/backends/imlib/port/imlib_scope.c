/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_imlib_scope.h"
#include <setjmp.h>
#include <stdatomic.h>
#include <stdlib.h>

struct evl_imlib_scope {
    esp_vision_libs_context_t context;
    evl_workspace_mark_t mark;
    jmp_buf unwind;
    volatile esp_vision_libs_status_t error;
    void (*volatile cleanup)(void *);
    void *volatile cleanup_user;
};

static atomic_flag imlib_busy = ATOMIC_FLAG_INIT;

bool evl_imlib_try_lock(void)
{
    return !atomic_flag_test_and_set_explicit(&imlib_busy, memory_order_acquire);
}

void evl_imlib_unlock(void)
{
    atomic_flag_clear_explicit(&imlib_busy, memory_order_release);
}

esp_vision_libs_status_t evl_imlib_execute(esp_vision_libs_context_t context,
                                           evl_imlib_callback_t callback, void *user)
{
    if (!context || !callback) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!evl_imlib_try_lock()) {
        evl_context_leave(context);
        return ESP_VISION_LIBS_BUSY;
    }
    evl_imlib_scope_t scope = {
        .context = context,
        .mark = evl_workspace_mark(context),
        .error = ESP_VISION_LIBS_BACKEND_ERROR,
    };
    if (setjmp(scope.unwind) == 0) {
        status = callback(&scope, user);
    } else {
        status = scope.error;
    }
    if (status < ESP_VISION_LIBS_OK || status > ESP_VISION_LIBS_CALLBACK_ERROR) {
        status = ESP_VISION_LIBS_BACKEND_ERROR;
    }
    /* Neither a normal error nor native longjmp may retain scratch or locks. */
    if (scope.cleanup) {
        scope.cleanup(scope.cleanup_user);
    }
    const esp_vision_libs_status_t restored = evl_workspace_restore(context, scope.mark);
    evl_imlib_unlock();
    evl_context_leave(context);
    return restored == ESP_VISION_LIBS_OK ? status : restored;
}

esp_vision_libs_status_t evl_imlib_alloc(evl_imlib_scope_t *scope, evl_pool_t pool,
                                         size_t size, size_t alignment, void **output)
{
    if (!scope) {
        if (output) {
            *output = NULL;
        }
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return evl_workspace_alloc(scope->context, pool, size, alignment, output);
}

void evl_imlib_fail(evl_imlib_scope_t *scope, esp_vision_libs_status_t error)
{
    /* A missing/live-expired scope is an internal programming error, not an
     * application error API. Never continue an unprotected algorithm. */
    if (!scope) {
        abort();
    }
    scope->error = error <= ESP_VISION_LIBS_OK || error > ESP_VISION_LIBS_CALLBACK_ERROR ? ESP_VISION_LIBS_BACKEND_ERROR : error;
    longjmp(scope->unwind, 1);
}

esp_vision_libs_context_t evl_imlib_context(evl_imlib_scope_t *scope)
{
    return scope ? scope->context : NULL;
}

void evl_imlib_set_cleanup(evl_imlib_scope_t *scope, void (*cleanup)(void *), void *user)
{
    scope->cleanup = cleanup;
    scope->cleanup_user = user;
}
