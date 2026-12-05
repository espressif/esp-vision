/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_PORT_H
#define EVL_PORT_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    EVL_POOL_INTERNAL = 0,
    EVL_POOL_PSRAM = 1
} evl_pool_t;

/* Private port seam. Allocation must not silently select another pool, and
 * must provide at least max_align_t alignment. Size is already budgeted.
 * Tests replace this file's implementation, never the resource core. */
void *evl_port_alloc(size_t size, evl_pool_t pool);
void evl_port_free(void *pointer);
uint64_t evl_port_now_us(void);
void evl_port_yield(void);
#ifdef __cplusplus
}
#endif
#endif
