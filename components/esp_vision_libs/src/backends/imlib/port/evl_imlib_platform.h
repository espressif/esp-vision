/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_IMLIB_PLATFORM_H
#define EVL_IMLIB_PLATFORM_H
#include "evl_imlib_scope.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
esp_vision_libs_status_t evl_native_execute(esp_vision_libs_context_t context,
                                            evl_imlib_callback_t callback, void *user);
/* A synchronous foreign callback may use a different context while its
 * parent kernel is paused. The parent's context remains guarded. */
void *evl_native_pause(void);
void evl_native_resume(void *state);
esp_vision_libs_status_t evl_native_execute_temporary(size_t workspace_bytes, bool prefer_internal,
                                                      evl_imlib_callback_t callback, void *user);
typedef esp_vision_libs_status_t (*evl_native_grow_fn)(void *user, size_t size, void **data, size_t *capacity);
void evl_native_growing_buffer(void *data, evl_native_grow_fn grow, void *user);
void *evl_native_realloc_capacity(void *ptr, size_t *capacity);
void *evl_native_malloc(size_t size);
void *evl_native_malloc0(size_t size);
void *evl_native_realloc(void *ptr, size_t size);
void evl_native_free(void *ptr);
void evl_native_fail(esp_vision_libs_status_t status);
bool evl_native_scratch_bound(size_t payload_bytes, size_t *workspace_bytes);
uint32_t evl_native_ticks_ms(void);
uint32_t evl_native_ticks_us(void);
void evl_native_poll(void);
#ifdef __cplusplus
}
#endif
#define m_malloc evl_native_malloc
#define m_malloc0 evl_native_malloc0
#define m_realloc evl_native_realloc
#define m_free evl_native_free
#define mp_event_handle_nowait evl_native_poll
#define mp_hal_ticks_ms evl_native_ticks_ms
#define mp_hal_ticks_us evl_native_ticks_us
#endif
