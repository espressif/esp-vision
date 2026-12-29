/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#define _POSIX_C_SOURCE 200809L
#include "host_runtime.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MEDIA_TEST_MAX_HEAP_ALLOCS 8192U

struct media_test_semaphore {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    UBaseType_t count;
    UBaseType_t maximum;
    bool deleted;
};

struct media_test_queue {
    pthread_mutex_t lock;
    pthread_cond_t readable;
    pthread_cond_t writable;
    unsigned char *items;
    UBaseType_t capacity;
    UBaseType_t item_size;
    UBaseType_t head;
    UBaseType_t count;
    bool deleted;
};

struct media_test_task {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t changed;
    TaskFunction_t entry;
    void *argument;
    char name[32];
    uint32_t stack_depth;
    UBaseType_t priority;
    BaseType_t core_id;
    uint32_t notification_count;
    eTaskState state;
    bool delete_requested;
    bool static_storage;
    bool finished;
    bool joined;
};

typedef struct {
    void *pointer;
    size_t bytes;
    uint32_t capabilities;
} heap_record_t;

static pthread_mutex_t stats_lock = PTHREAD_MUTEX_INITIALIZER;
static heap_record_t heap_records[MEDIA_TEST_MAX_HEAP_ALLOCS];
static size_t heap_calls;
static size_t heap_fail_at;
static size_t heap_live_blocks;
static size_t heap_live_bytes;
static size_t calloc_calls;
static size_t calloc_fail_at;
static size_t semaphore_calls;
static size_t semaphore_fail_at;
static size_t semaphore_live_count;
static size_t task_calls;
static size_t task_fail_at;
static size_t task_live_count;
static size_t task_delete_calls;
static TaskHandle_t last_created_task;
static uint32_t last_heap_capabilities;
static size_t last_heap_alignment;
static pthread_mutex_t suspend_gate_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t suspend_gate_changed = PTHREAD_COND_INITIALIZER;
static bool hold_before_suspend;
static bool suspend_gate_arrived;
static bool suspend_gate_released;
static _Thread_local TaskHandle_t current_task;
static _Thread_local BaseType_t current_core;

_Static_assert(sizeof(struct media_test_task) <= sizeof(StaticTask_t), "static FreeRTOS task buffer is too small");

static struct timespec deadline_after(TickType_t ticks)
{
    struct timespec deadline;
    assert(clock_gettime(CLOCK_REALTIME, &deadline) == 0);
    uint64_t nanoseconds = (uint64_t)deadline.tv_nsec + (uint64_t)ticks * 1000000ULL;
    deadline.tv_sec += (time_t)(nanoseconds / 1000000000ULL);
    deadline.tv_nsec = (long)(nanoseconds % 1000000000ULL);
    return deadline;
}

static bool fail_call(size_t call, size_t target)
{
    return target && call == target;
}

void media_test_runtime_reset(void)
{
    pthread_mutex_lock(&stats_lock);
    assert(heap_live_blocks == 0 && heap_live_bytes == 0);
    assert(semaphore_live_count == 0 && task_live_count == 0);
    heap_calls = heap_fail_at = calloc_calls = calloc_fail_at = 0;
    semaphore_calls = semaphore_fail_at = task_calls = task_fail_at = 0;
    task_delete_calls = 0;
    last_created_task = NULL;
    last_heap_capabilities = 0;
    last_heap_alignment = 0;
    memset(heap_records, 0, sizeof(heap_records));
    pthread_mutex_unlock(&stats_lock);
    pthread_mutex_lock(&suspend_gate_lock);
    hold_before_suspend = false;
    suspend_gate_arrived = false;
    suspend_gate_released = false;
    pthread_mutex_unlock(&suspend_gate_lock);
}

void media_test_fail_calloc_at(size_t call)
{
    pthread_mutex_lock(&stats_lock);
    calloc_calls = 0;
    calloc_fail_at = call;
    pthread_mutex_unlock(&stats_lock);
}

void media_test_fail_heap_at(size_t call)
{
    pthread_mutex_lock(&stats_lock);
    heap_calls = 0;
    heap_fail_at = call;
    pthread_mutex_unlock(&stats_lock);
}

void media_test_fail_semaphore_at(size_t call)
{
    pthread_mutex_lock(&stats_lock);
    semaphore_calls = 0;
    semaphore_fail_at = call;
    pthread_mutex_unlock(&stats_lock);
}

void media_test_fail_task_at(size_t call)
{
    pthread_mutex_lock(&stats_lock);
    task_calls = 0;
    task_fail_at = call;
    pthread_mutex_unlock(&stats_lock);
}

size_t media_test_calloc_calls(void)
{
    pthread_mutex_lock(&stats_lock);
    size_t result = calloc_calls;
    pthread_mutex_unlock(&stats_lock);
    return result;
}

size_t media_test_heap_calls(void)
{
    pthread_mutex_lock(&stats_lock);
    size_t result = heap_calls;
    pthread_mutex_unlock(&stats_lock);
    return result;
}

size_t media_test_heap_live_blocks(void)
{
    pthread_mutex_lock(&stats_lock);
    size_t result = heap_live_blocks;
    pthread_mutex_unlock(&stats_lock);
    return result;
}

size_t media_test_heap_live_bytes(void)
{
    pthread_mutex_lock(&stats_lock);
    size_t result = heap_live_bytes;
    pthread_mutex_unlock(&stats_lock);
    return result;
}

size_t media_test_semaphore_live_count(void)
{
    pthread_mutex_lock(&stats_lock);
    size_t result = semaphore_live_count;
    pthread_mutex_unlock(&stats_lock);
    return result;
}

size_t media_test_task_live_count(void)
{
    pthread_mutex_lock(&stats_lock);
    size_t result = task_live_count;
    pthread_mutex_unlock(&stats_lock);
    return result;
}

size_t media_test_task_delete_calls(void)
{
    pthread_mutex_lock(&stats_lock);
    size_t result = task_delete_calls;
    pthread_mutex_unlock(&stats_lock);
    return result;
}

eTaskState media_test_last_task_state(void)
{
    pthread_mutex_lock(&stats_lock);
    TaskHandle_t task = last_created_task;
    pthread_mutex_unlock(&stats_lock);
    return eTaskGetState(task);
}

uint32_t media_test_last_heap_capabilities(void)
{
    pthread_mutex_lock(&stats_lock);
    uint32_t result = last_heap_capabilities;
    pthread_mutex_unlock(&stats_lock);
    return result;
}

size_t media_test_last_heap_alignment(void)
{
    pthread_mutex_lock(&stats_lock);
    size_t result = last_heap_alignment;
    pthread_mutex_unlock(&stats_lock);
    return result;
}

void media_test_hold_before_suspend(bool hold)
{
    pthread_mutex_lock(&suspend_gate_lock);
    hold_before_suspend = hold;
    suspend_gate_arrived = false;
    suspend_gate_released = !hold;
    pthread_cond_broadcast(&suspend_gate_changed);
    pthread_mutex_unlock(&suspend_gate_lock);
}

bool media_test_wait_before_suspend(uint32_t timeout_ms)
{
    pthread_mutex_lock(&suspend_gate_lock);
    const struct timespec deadline = deadline_after(timeout_ms);
    while (!suspend_gate_arrived) {
        if (pthread_cond_timedwait(&suspend_gate_changed, &suspend_gate_lock, &deadline) == ETIMEDOUT) {
            pthread_mutex_unlock(&suspend_gate_lock);
            return false;
        }
    }
    pthread_mutex_unlock(&suspend_gate_lock);
    return true;
}

void media_test_release_suspend(void)
{
    pthread_mutex_lock(&suspend_gate_lock);
    suspend_gate_released = true;
    hold_before_suspend = false;
    pthread_cond_broadcast(&suspend_gate_changed);
    pthread_mutex_unlock(&suspend_gate_lock);
}

void *__real_calloc(size_t count, size_t bytes);

void *__wrap_calloc(size_t count, size_t bytes)
{
    pthread_mutex_lock(&stats_lock);
    const size_t call = ++calloc_calls;
    const bool fail = fail_call(call, calloc_fail_at);
    pthread_mutex_unlock(&stats_lock);
    return fail ? NULL : __real_calloc(count, bytes);
}

void *heap_caps_aligned_alloc(size_t alignment, size_t size, uint32_t capabilities)
{
    pthread_mutex_lock(&stats_lock);
    const size_t call = ++heap_calls;
    const bool fail = fail_call(call, heap_fail_at);
    last_heap_capabilities = capabilities;
    last_heap_alignment = alignment;
    pthread_mutex_unlock(&stats_lock);
    if (fail || !size || alignment < sizeof(void *) || (alignment & (alignment - 1U))) {
        return NULL;
    }
    void *pointer = NULL;
    if (posix_memalign(&pointer, alignment, size) != 0) {
        return NULL;
    }
    pthread_mutex_lock(&stats_lock);
    size_t slot = 0;
    while (slot < MEDIA_TEST_MAX_HEAP_ALLOCS && heap_records[slot].pointer) {
        ++slot;
    }
    assert(slot < MEDIA_TEST_MAX_HEAP_ALLOCS);
    heap_records[slot] = (heap_record_t) {
        pointer, size, capabilities
    };
    ++heap_live_blocks;
    heap_live_bytes += size;
    pthread_mutex_unlock(&stats_lock);
    return pointer;
}

void *heap_caps_malloc(size_t size, uint32_t capabilities)
{
    return heap_caps_aligned_alloc(_Alignof(max_align_t), size, capabilities);
}

void heap_caps_free(void *pointer)
{
    if (!pointer) {
        return;
    }
    pthread_mutex_lock(&stats_lock);
    size_t slot = 0;
    while (slot < MEDIA_TEST_MAX_HEAP_ALLOCS && heap_records[slot].pointer != pointer) {
        ++slot;
    }
    assert(slot < MEDIA_TEST_MAX_HEAP_ALLOCS && heap_live_blocks && heap_live_bytes >= heap_records[slot].bytes);
    heap_live_bytes -= heap_records[slot].bytes;
    --heap_live_blocks;
    memset(&heap_records[slot], 0, sizeof(heap_records[slot]));
    pthread_mutex_unlock(&stats_lock);
    free(pointer);
}

void *heap_caps_calloc(size_t count, size_t size, uint32_t capabilities)
{
    if (!count || !size || count > SIZE_MAX / size) {
        return NULL;
    }
    const size_t bytes = count * size;
    void *pointer = heap_caps_aligned_alloc(_Alignof(max_align_t), bytes, capabilities);
    if (pointer) {
        memset(pointer, 0, bytes);
    }
    return pointer;
}

int64_t esp_timer_get_time(void)
{
    struct timespec now;
    assert(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
    return (int64_t)now.tv_sec * 1000000LL + now.tv_nsec / 1000LL;
}

static SemaphoreHandle_t semaphore_create(UBaseType_t maximum, UBaseType_t initial)
{
    if (!maximum || initial > maximum) {
        return NULL;
    }
    pthread_mutex_lock(&stats_lock);
    const size_t call = ++semaphore_calls;
    const bool fail = fail_call(call, semaphore_fail_at);
    pthread_mutex_unlock(&stats_lock);
    if (fail) {
        return NULL;
    }
    SemaphoreHandle_t semaphore = malloc(sizeof(*semaphore));
    if (!semaphore) {
        return NULL;
    }
    memset(semaphore, 0, sizeof(*semaphore));
    if (pthread_mutex_init(&semaphore->lock, NULL) != 0 || pthread_cond_init(&semaphore->changed, NULL) != 0) {
        free(semaphore);
        return NULL;
    }
    semaphore->count = initial;
    semaphore->maximum = maximum;
    pthread_mutex_lock(&stats_lock);
    ++semaphore_live_count;
    pthread_mutex_unlock(&stats_lock);
    return semaphore;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    return semaphore_create(1, 1);
}

SemaphoreHandle_t xSemaphoreCreateBinary(void)
{
    return semaphore_create(1, 0);
}

SemaphoreHandle_t xSemaphoreCreateCounting(UBaseType_t maximum_count, UBaseType_t initial_count)
{
    return semaphore_create(maximum_count, initial_count);
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t ticks_to_wait)
{
    if (!semaphore) {
        return pdFALSE;
    }
    TaskHandle_t task = current_task;
    if (task) {
        pthread_mutex_lock(&task->lock);
        if (task->state != eSuspended && task->state != eDeleted) {
            task->state = eBlocked;
        }
        pthread_mutex_unlock(&task->lock);
    }
    pthread_mutex_lock(&semaphore->lock);
    struct timespec deadline = {0};
    if (ticks_to_wait != portMAX_DELAY && ticks_to_wait) {
        deadline = deadline_after(ticks_to_wait);
    }
    while (!semaphore->count && !semaphore->deleted) {
        if (!ticks_to_wait) {
            pthread_mutex_unlock(&semaphore->lock);
            if (task) {
                pthread_mutex_lock(&task->lock);
                if (task->state != eSuspended && task->state != eDeleted) {
                    task->state = eRunning;
                }
                pthread_mutex_unlock(&task->lock);
            }
            return pdFALSE;
        }
        int status = ticks_to_wait == portMAX_DELAY ?
                     pthread_cond_wait(&semaphore->changed, &semaphore->lock) :
                     pthread_cond_timedwait(&semaphore->changed, &semaphore->lock, &deadline);
        if (status == ETIMEDOUT) {
            pthread_mutex_unlock(&semaphore->lock);
            if (task) {
                pthread_mutex_lock(&task->lock);
                if (task->state != eSuspended && task->state != eDeleted) {
                    task->state = eRunning;
                }
                pthread_mutex_unlock(&task->lock);
            }
            return pdFALSE;
        }
        assert(status == 0);
    }
    const bool available = !semaphore->deleted && semaphore->count;
    if (available) {
        --semaphore->count;
    }
    pthread_mutex_unlock(&semaphore->lock);
    if (task) {
        pthread_mutex_lock(&task->lock);
        if (task->state != eSuspended && task->state != eDeleted) {
            task->state = eRunning;
        }
        pthread_mutex_unlock(&task->lock);
    }
    return available ? pdTRUE : pdFALSE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore)
{
    if (!semaphore) {
        return pdFALSE;
    }
    pthread_mutex_lock(&semaphore->lock);
    if (semaphore->deleted || semaphore->count >= semaphore->maximum) {
        pthread_mutex_unlock(&semaphore->lock);
        return pdFALSE;
    }
    ++semaphore->count;
    pthread_cond_signal(&semaphore->changed);
    pthread_mutex_unlock(&semaphore->lock);
    return pdTRUE;
}

BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t semaphore, BaseType_t *higher_priority_task_woken)
{
    if (higher_priority_task_woken) {
        *higher_priority_task_woken = pdFALSE;
    }
    return xSemaphoreGive(semaphore);
}

void vSemaphoreDelete(SemaphoreHandle_t semaphore)
{
    if (!semaphore) {
        return;
    }
    pthread_mutex_lock(&semaphore->lock);
    semaphore->deleted = true;
    pthread_cond_broadcast(&semaphore->changed);
    pthread_mutex_unlock(&semaphore->lock);
    pthread_cond_destroy(&semaphore->changed);
    pthread_mutex_destroy(&semaphore->lock);
    pthread_mutex_lock(&stats_lock);
    assert(semaphore_live_count);
    --semaphore_live_count;
    pthread_mutex_unlock(&stats_lock);
    free(semaphore);
}

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size)
{
    if (!length || !item_size || length > SIZE_MAX / item_size) {
        return NULL;
    }
    QueueHandle_t queue = malloc(sizeof(*queue));
    if (!queue) {
        return NULL;
    }
    memset(queue, 0, sizeof(*queue));
    queue->items = malloc((size_t)length * item_size);
    if (!queue->items || pthread_mutex_init(&queue->lock, NULL) != 0 ||
            pthread_cond_init(&queue->readable, NULL) != 0 || pthread_cond_init(&queue->writable, NULL) != 0) {
        free(queue->items);
        free(queue);
        return NULL;
    }
    queue->capacity = length;
    queue->item_size = item_size;
    return queue;
}

static BaseType_t queue_wait(pthread_cond_t *condition, pthread_mutex_t *lock, TickType_t ticks)
{
    if (!ticks) {
        return ETIMEDOUT;
    }
    if (ticks == portMAX_DELAY) {
        return pthread_cond_wait(condition, lock);
    }
    const struct timespec deadline = deadline_after(ticks);
    return pthread_cond_timedwait(condition, lock, &deadline);
}

BaseType_t xQueueSend(QueueHandle_t queue, const void *item, TickType_t ticks_to_wait)
{
    if (!queue || !item) {
        return pdFALSE;
    }
    pthread_mutex_lock(&queue->lock);
    while (queue->count == queue->capacity && !queue->deleted) {
        if (queue_wait(&queue->writable, &queue->lock, ticks_to_wait) == ETIMEDOUT) {
            pthread_mutex_unlock(&queue->lock);
            return pdFALSE;
        }
    }
    if (queue->deleted) {
        pthread_mutex_unlock(&queue->lock);
        return pdFALSE;
    }
    const UBaseType_t index = (queue->head + queue->count) % queue->capacity;
    memcpy(queue->items + (size_t)index * queue->item_size, item, queue->item_size);
    ++queue->count;
    pthread_cond_signal(&queue->readable);
    pthread_mutex_unlock(&queue->lock);
    return pdTRUE;
}

BaseType_t xQueueSendToBack(QueueHandle_t queue, const void *item, TickType_t ticks_to_wait)
{
    return xQueueSend(queue, item, ticks_to_wait);
}

BaseType_t xQueueReceive(QueueHandle_t queue, void *item, TickType_t ticks_to_wait)
{
    if (!queue || !item) {
        return pdFALSE;
    }
    pthread_mutex_lock(&queue->lock);
    while (!queue->count && !queue->deleted) {
        if (queue_wait(&queue->readable, &queue->lock, ticks_to_wait) == ETIMEDOUT) {
            pthread_mutex_unlock(&queue->lock);
            return pdFALSE;
        }
    }
    if (!queue->count) {
        pthread_mutex_unlock(&queue->lock);
        return pdFALSE;
    }
    memcpy(item, queue->items + (size_t)queue->head * queue->item_size, queue->item_size);
    queue->head = (queue->head + 1U) % queue->capacity;
    --queue->count;
    pthread_cond_signal(&queue->writable);
    pthread_mutex_unlock(&queue->lock);
    return pdTRUE;
}

UBaseType_t uxQueueMessagesWaiting(QueueHandle_t queue)
{
    if (!queue) {
        return 0;
    }
    pthread_mutex_lock(&queue->lock);
    UBaseType_t count = queue->count;
    pthread_mutex_unlock(&queue->lock);
    return count;
}

void vQueueDelete(QueueHandle_t queue)
{
    if (!queue) {
        return;
    }
    pthread_mutex_lock(&queue->lock);
    queue->deleted = true;
    pthread_cond_broadcast(&queue->readable);
    pthread_cond_broadcast(&queue->writable);
    pthread_mutex_unlock(&queue->lock);
    pthread_cond_destroy(&queue->readable);
    pthread_cond_destroy(&queue->writable);
    pthread_mutex_destroy(&queue->lock);
    free(queue->items);
    free(queue);
}

static void task_mark_finished(void *argument)
{
    TaskHandle_t task = argument;
    pthread_mutex_lock(&task->lock);
    task->finished = true;
    if (task->state != eSuspended) {
        task->state = eDeleted;
    }
    pthread_cond_broadcast(&task->changed);
    pthread_mutex_unlock(&task->lock);
    current_task = NULL;
}

static void *task_entry(void *argument)
{
    TaskHandle_t task = argument;
    current_task = task;
    current_core = task->core_id;
    pthread_mutex_lock(&task->lock);
    task->state = eRunning;
    pthread_mutex_unlock(&task->lock);
    pthread_cleanup_push(task_mark_finished, task);
    task->entry(task->argument);
    pthread_cleanup_pop(1);
    return NULL;
}

static TaskHandle_t task_create(TaskFunction_t entry, const char *name, uint32_t stack_depth,
                                void *argument, UBaseType_t priority, BaseType_t core_id,
                                TaskHandle_t storage, bool static_storage)
{
    if (!entry || !stack_depth || core_id < 0 || core_id >= 2) {
        return NULL;
    }
    pthread_mutex_lock(&stats_lock);
    const size_t call = ++task_calls;
    const bool fail = fail_call(call, task_fail_at);
    pthread_mutex_unlock(&stats_lock);
    if (fail) {
        return NULL;
    }
    TaskHandle_t task = storage ? storage : malloc(sizeof(*task));
    if (!task) {
        return NULL;
    }
    memset(task, 0, sizeof(*task));
    task->entry = entry;
    task->argument = argument;
    task->stack_depth = stack_depth;
    task->priority = priority;
    task->core_id = core_id;
    task->state = eReady;
    task->static_storage = static_storage;
    if (name) {
        strncpy(task->name, name, sizeof(task->name) - 1U);
    }
    if (pthread_mutex_init(&task->lock, NULL) != 0 || pthread_cond_init(&task->changed, NULL) != 0) {
        if (!static_storage) {
            free(task);
        }
        return NULL;
    }
    if (pthread_create(&task->thread, NULL, task_entry, task) != 0) {
        pthread_cond_destroy(&task->changed);
        pthread_mutex_destroy(&task->lock);
        if (!static_storage) {
            free(task);
        }
        return NULL;
    }
    pthread_mutex_lock(&stats_lock);
    ++task_live_count;
    last_created_task = task;
    pthread_mutex_unlock(&stats_lock);
    return task;
}

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t entry, const char *name,
                                   uint32_t stack_depth, void *argument,
                                   UBaseType_t priority, TaskHandle_t *out_task,
                                   BaseType_t core_id)
{
    if (out_task) {
        *out_task = NULL;
    }
    if (!out_task) {
        return pdFAIL;
    }
    *out_task = task_create(entry, name, stack_depth, argument, priority, core_id, NULL, false);
    return *out_task ? pdPASS : pdFAIL;
}

BaseType_t xTaskCreatePinnedToCoreWithCaps(TaskFunction_t entry, const char *name,
                                           configSTACK_DEPTH_TYPE stack_depth,
                                           void *argument, UBaseType_t priority,
                                           TaskHandle_t *out_task, BaseType_t core_id,
                                           UBaseType_t memory_caps)
{
    (void)memory_caps;
    if (out_task) {
        *out_task = NULL;
    }
    if (!out_task) {
        return pdFAIL;
    }
    *out_task = task_create(entry, name, stack_depth, argument, priority, core_id, NULL, false);
    return *out_task ? pdPASS : pdFAIL;
}

TaskHandle_t xTaskCreateStaticPinnedToCore(TaskFunction_t entry, const char *name,
                                           configSTACK_DEPTH_TYPE stack_depth,
                                           void *argument, UBaseType_t priority,
                                           StackType_t *stack_buffer,
                                           StaticTask_t *task_buffer,
                                           BaseType_t core_id)
{
    if (!stack_buffer || !task_buffer) {
        return NULL;
    }
    return task_create(entry, name, stack_depth, argument, priority, core_id,
                       (TaskHandle_t)task_buffer, true);
}

void vTaskDelete(TaskHandle_t task)
{
    if (!task) {
        pthread_exit(NULL);
    }
    if (pthread_equal(pthread_self(), task->thread)) {
        pthread_exit(NULL);
    }
    pthread_mutex_lock(&task->lock);
    if (task->static_storage) {
        assert(task->state == eSuspended);
    }
    task->delete_requested = true;
    task->state = eDeleted;
    pthread_cond_broadcast(&task->changed);
    const bool finished = task->finished;
    pthread_mutex_unlock(&task->lock);
    if (!finished) {
        if (!task->static_storage) {
            pthread_cancel(task->thread);
        }
    }
    if (!task->joined) {
        assert(pthread_join(task->thread, NULL) == 0);
        task->joined = true;
    }
    pthread_cond_destroy(&task->changed);
    pthread_mutex_destroy(&task->lock);
    pthread_mutex_lock(&stats_lock);
    assert(task_live_count);
    --task_live_count;
    ++task_delete_calls;
    pthread_mutex_unlock(&stats_lock);
    if (!task->static_storage) {
        free(task);
    }
}

void vTaskDelay(TickType_t ticks)
{
    TaskHandle_t task = current_task;
    if (task) {
        pthread_mutex_lock(&task->lock);
        if (task->state != eSuspended && task->state != eDeleted) {
            task->state = eBlocked;
        }
        pthread_mutex_unlock(&task->lock);
    }
    struct timespec duration = {
        .tv_sec = (time_t)(ticks / 1000U),
        .tv_nsec = (long)(ticks % 1000U) * 1000000L,
    };
    nanosleep(&duration, NULL);
    if (task) {
        pthread_mutex_lock(&task->lock);
        if (task->state != eSuspended && task->state != eDeleted) {
            task->state = eRunning;
        }
        pthread_mutex_unlock(&task->lock);
    }
}

void vTaskSuspend(TaskHandle_t task)
{
    if (task && task != current_task) {
        pthread_mutex_lock(&task->lock);
        task->state = eSuspended;
        pthread_cond_broadcast(&task->changed);
        pthread_mutex_unlock(&task->lock);
        return;
    }
    task = current_task;
    assert(task);

    pthread_mutex_lock(&suspend_gate_lock);
    if (hold_before_suspend) {
        suspend_gate_arrived = true;
        pthread_cond_broadcast(&suspend_gate_changed);
        while (!suspend_gate_released) {
            pthread_cond_wait(&suspend_gate_changed, &suspend_gate_lock);
        }
    }
    pthread_mutex_unlock(&suspend_gate_lock);

    pthread_mutex_lock(&task->lock);
    task->state = eSuspended;
    pthread_cond_broadcast(&task->changed);
    while (!task->delete_requested) {
        pthread_cond_wait(&task->changed, &task->lock);
    }
    pthread_mutex_unlock(&task->lock);
    pthread_exit(NULL);
}

TickType_t xTaskGetTickCount(void)
{
    return (TickType_t)(esp_timer_get_time() / 1000U);
}

TaskHandle_t xTaskGetCurrentTaskHandle(void)
{
    return current_task;
}

UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t task)
{
    return task ? task->stack_depth : 0;
}

UBaseType_t uxTaskGetStackHighWaterMark2(TaskHandle_t task)
{
    return uxTaskGetStackHighWaterMark(task);
}

eTaskState eTaskGetState(TaskHandle_t task)
{
    if (!task) {
        return eDeleted;
    }
    pthread_mutex_lock(&task->lock);
    eTaskState state = task->state;
    pthread_mutex_unlock(&task->lock);
    return state;
}

BaseType_t xPortGetCoreID(void)
{
    return current_task ? current_core : 0;
}

void xTaskNotifyGive(TaskHandle_t task)
{
    if (!task) {
        return;
    }
    pthread_mutex_lock(&task->lock);
    ++task->notification_count;
    pthread_cond_broadcast(&task->changed);
    pthread_mutex_unlock(&task->lock);
}

uint32_t ulTaskNotifyTake(BaseType_t clear_count_on_exit, TickType_t ticks_to_wait)
{
    TaskHandle_t task = current_task;
    if (!task) {
        return 0;
    }
    pthread_mutex_lock(&task->lock);
    struct timespec deadline = {0};
    if (ticks_to_wait != portMAX_DELAY && ticks_to_wait) {
        deadline = deadline_after(ticks_to_wait);
    }
    while (!task->notification_count && !task->finished) {
        if (!ticks_to_wait) {
            pthread_mutex_unlock(&task->lock);
            return 0;
        }
        int status = ticks_to_wait == portMAX_DELAY ?
                     pthread_cond_wait(&task->changed, &task->lock) :
                     pthread_cond_timedwait(&task->changed, &task->lock, &deadline);
        if (status == ETIMEDOUT) {
            pthread_mutex_unlock(&task->lock);
            return 0;
        }
        assert(status == 0);
    }
    uint32_t result = task->notification_count;
    if (result) {
        if (clear_count_on_exit) {
            task->notification_count = 0;
        } else {
            --task->notification_count;
        }
    }
    pthread_mutex_unlock(&task->lock);
    return result;
}
