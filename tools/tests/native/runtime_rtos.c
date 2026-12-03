/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "freertos/FreeRTOS.h"
#include "esp_heap_caps.h"
#include <stdatomic.h>
static _Thread_local TaskHandle_t current;
static _Thread_local struct test_task external_task;
static _Thread_local atomic_bool *observed_wait;

void runtime_rtos_observe_wait(atomic_bool *waited)
{
    observed_wait = waited;
}
SemaphoreHandle_t xSemaphoreCreateBinary(void)
{
    SemaphoreHandle_t s = calloc(1, sizeof(*s));
    assert(s && !pthread_mutex_init(&s->mutex, NULL) && !pthread_cond_init(&s->changed, NULL));
    return s;
}
SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    SemaphoreHandle_t s = xSemaphoreCreateBinary();
    s->count = 1;
    return s;
}
int xSemaphoreTake(SemaphoreHandle_t s, TickType_t ticks)
{
    pthread_mutex_lock(&s->mutex);
    while (!s->count && ticks) {
        if (observed_wait) {
            atomic_store(observed_wait, true);
        }
        pthread_cond_wait(&s->changed, &s->mutex);
    }
    bool taken = s->count != 0;
    if (taken) {
        --s->count;
    }
    pthread_mutex_unlock(&s->mutex);
    return taken;
}
void xSemaphoreGive(SemaphoreHandle_t s)
{
    pthread_mutex_lock(&s->mutex);
    s->count = 1;
    pthread_cond_signal(&s->changed);
    pthread_mutex_unlock(&s->mutex);
}
void vSemaphoreDelete(SemaphoreHandle_t s)
{
    pthread_cond_destroy(&s->changed);
    pthread_mutex_destroy(&s->mutex);
    free(s);
}
QueueHandle_t xQueueCreate(unsigned count, size_t bytes)
{
    QueueHandle_t q = calloc(1, sizeof(*q));
    assert(q && count == 1 && bytes <= sizeof(q->payload));
    q->bytes = bytes;
    q->empty = xSemaphoreCreateMutex();
    q->full = xSemaphoreCreateBinary();
    return q;
}
int xQueueSend(QueueHandle_t q, const void *item, TickType_t ticks)
{
    assert(xSemaphoreTake(q->empty, ticks));
    memcpy(q->payload, item, q->bytes);
    xSemaphoreGive(q->full);
    return pdTRUE;
}
int xQueueReceive(QueueHandle_t q, void *item, TickType_t ticks)
{
    if (!xSemaphoreTake(q->full, ticks)) {
        return 0;
    }
    memcpy(item, q->payload, q->bytes);
    xSemaphoreGive(q->empty);
    return pdTRUE;
}
void vQueueDelete(QueueHandle_t q)
{
    vSemaphoreDelete(q->empty);
    vSemaphoreDelete(q->full);
    free(q);
}
static void *entry(void *context)
{
    current = context;
    current->entry(current->context);
    return NULL;
}
int xTaskCreateWithCaps(void (*fn)(void *), const char *name, unsigned stack,
                        void *context, unsigned priority, TaskHandle_t *task, unsigned caps)
{
    (void)name;
    (void)stack;
    (void)priority;
    (void)caps;
    *task = calloc(1, sizeof(**task));
    assert(*task);
    (*task)->entry = fn;
    (*task)->context = context;
    assert(!pthread_create(&(*task)->thread, NULL, entry, *task));
    return pdPASS;
}
void vTaskDeleteWithCaps(TaskHandle_t task)
{
    assert(!pthread_join(task->thread, NULL));
    free(task);
}
void vTaskSuspend(TaskHandle_t task)
{
    assert(!task);
    pthread_exit(NULL);
}
TaskHandle_t xTaskGetCurrentTaskHandle(void)
{
    return current ? current : &external_task;
}
void xTaskNotifyGive(TaskHandle_t task)
{
    (void)task;
}
unsigned ulTaskNotifyTake(int clear, TickType_t ticks)
{
    (void)clear;
    (void)ticks;
    struct timespec delay = {.tv_nsec = 1000000};
    nanosleep(&delay, NULL);
    return 0;
}
void *heap_caps_malloc(size_t size, uint32_t caps)
{
    assert(caps == (MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL));
    return malloc(size);
}
void *heap_caps_aligned_alloc(size_t alignment, size_t size, uint32_t caps)
{
    assert(caps == (MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL));
    void *memory = NULL;
    return posix_memalign(&memory, alignment, size) == 0 ? memory : NULL;
}
