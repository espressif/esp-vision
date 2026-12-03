/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_ESPDL_ARENA_H
#define EVL_ESPDL_ARENA_H
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Nonblocking, task-owned scope around synchronous ESP-DL model construction.
 * A false begin means another Libs load is active (or the limit is zero).
 * Always end a successful scope; query rejection before ending it. */
bool evl_espdl_arena_begin(size_t limit);
bool evl_espdl_arena_active(void);
void evl_espdl_arena_note_allocation_failure(void);
bool evl_espdl_arena_failed(void);
void evl_espdl_arena_end(void);

/* Called by the checked ESP-DL build copy before either arena allocation.
 * Unrelated callers retain the backend's original allocation behavior. */
bool evl_espdl_arena_allow(size_t internal_size, size_t psram_size);
#ifdef __cplusplus
}
#endif
#endif
