/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_IMLIB_SCOPE_H
#define EVL_IMLIB_SCOPE_H

#include "evl_resource.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Context -> imlib lock order, scratch rewind and error unwind for imlib.
 * Callbacks run synchronously and must not throw across this C boundary. */
typedef struct evl_imlib_scope evl_imlib_scope_t;
typedef esp_vision_libs_status_t (*evl_imlib_callback_t)(evl_imlib_scope_t *scope, void *user);
bool evl_imlib_try_lock(void);
void evl_imlib_unlock(void);
esp_vision_libs_status_t evl_imlib_execute(esp_vision_libs_context_t context,
                                           evl_imlib_callback_t callback, void *user);
esp_vision_libs_status_t evl_imlib_alloc(evl_imlib_scope_t *scope, evl_pool_t pool,
                                         size_t size, size_t alignment, void **output);
esp_vision_libs_context_t evl_imlib_context(evl_imlib_scope_t *scope);
/* Cleanup must not throw, longjmp, allocate or call public APIs. */
void evl_imlib_set_cleanup(evl_imlib_scope_t *scope, void (*cleanup)(void *), void *user);
/* Aborts the current C callback and rewinds scratch; scope must be live. */
void evl_imlib_fail(evl_imlib_scope_t *scope, esp_vision_libs_status_t error);

#ifdef __cplusplus
}
#endif
#endif /* EVL_IMLIB_SCOPE_H */
