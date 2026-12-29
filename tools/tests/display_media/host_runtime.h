/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef MEDIA_TEST_HOST_RUNTIME_H
#define MEDIA_TEST_HOST_RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freertos/task.h"

void media_test_runtime_reset(void);
void media_test_fail_calloc_at(size_t call);
void media_test_fail_heap_at(size_t call);
void media_test_fail_semaphore_at(size_t call);
void media_test_fail_task_at(size_t call);
size_t media_test_calloc_calls(void);
size_t media_test_heap_calls(void);
size_t media_test_heap_live_blocks(void);
size_t media_test_heap_live_bytes(void);
size_t media_test_semaphore_live_count(void);
size_t media_test_task_live_count(void);
size_t media_test_task_delete_calls(void);
eTaskState media_test_last_task_state(void);
uint32_t media_test_last_heap_capabilities(void);
size_t media_test_last_heap_alignment(void);
void media_test_hold_before_suspend(bool hold);
bool media_test_wait_before_suspend(uint32_t timeout_ms);
void media_test_release_suspend(void);

#endif
