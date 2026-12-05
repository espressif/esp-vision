/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "host_port.h"
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <time.h>

typedef union {
    max_align_t alignment;
    struct {
        size_t size;
        evl_pool_t pool;
    } value;
} allocation_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static size_t calls, failure_call, blocks, live[2];
static bool disabled[2];

#ifdef EVL_FEATURE_TEST_HOOKS
static _Thread_local unsigned feature_scans;

void evl_feature_test_scan(void)
{
    ++feature_scans;
}

unsigned test_port_feature_scans(void)
{
    return feature_scans;
}
#endif

void test_port_reset(void)
{
    pthread_mutex_lock(&lock);
    assert(blocks == 0 && live[0] == 0 && live[1] == 0);
    calls = failure_call = 0;
    disabled[0] = disabled[1] = false;
    pthread_mutex_unlock(&lock);
}

void test_port_fail_at(size_t call)
{
    failure_call = call;
}
void test_port_disable_pool(evl_pool_t pool, bool disable)
{
    disabled[pool] = disable;
}
size_t test_port_calls(void)
{
    return calls;
}
size_t test_port_live(evl_pool_t pool)
{
    return live[pool];
}
size_t test_port_blocks(void)
{
    return blocks;
}

void *evl_port_alloc(size_t size, evl_pool_t pool)
{
    assert(pool == EVL_POOL_INTERNAL || pool == EVL_POOL_PSRAM);
    pthread_mutex_lock(&lock);
    ++calls;
    if (calls == failure_call || disabled[pool] || size > SIZE_MAX - sizeof(allocation_t)) {
        pthread_mutex_unlock(&lock);
        return NULL;
    }
    allocation_t *allocation = malloc(sizeof(*allocation) + size);
    if (allocation) {
        allocation->value.size = size;
        allocation->value.pool = pool;
        ++blocks;
        live[pool] += size;
    }
    pthread_mutex_unlock(&lock);
    return allocation ? allocation + 1 : NULL;
}

void evl_port_free(void *pointer)
{
    if (!pointer) {
        return;
    }
    allocation_t *allocation = (allocation_t *)pointer - 1;
    pthread_mutex_lock(&lock);
    assert(blocks && live[allocation->value.pool] >= allocation->value.size);
    live[allocation->value.pool] -= allocation->value.size;
    --blocks;
    pthread_mutex_unlock(&lock);
    free(allocation);
}

uint64_t evl_port_now_us(void)
{
    struct timespec now;
    assert(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
    return (uint64_t)now.tv_sec * 1000000 + (uint64_t)now.tv_nsec / 1000;
}

void evl_port_yield(void)
{
    sched_yield();
}
