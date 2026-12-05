/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sched.h>
typedef unsigned UBaseType_t;
typedef unsigned TickType_t;
#define pdTRUE 1
#define pdPASS 1
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(ms) (ms)
#define tskIDLE_PRIORITY 0
#define taskYIELD() sched_yield()
typedef struct test_semaphore {
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    unsigned count;
} *SemaphoreHandle_t;
typedef struct test_queue {
    SemaphoreHandle_t empty, full;
    size_t bytes;
    unsigned char payload[256];
} *QueueHandle_t;
typedef struct test_task {
    pthread_t thread;
    void (*entry)(void *);
    void *context;
} *TaskHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
int xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t ticks);
void xSemaphoreGive(SemaphoreHandle_t semaphore);
void vSemaphoreDelete(SemaphoreHandle_t semaphore);
QueueHandle_t xQueueCreate(unsigned count, size_t bytes);
int xQueueSend(QueueHandle_t queue, const void *item, TickType_t ticks);
int xQueueReceive(QueueHandle_t queue, void *item, TickType_t ticks);
void vQueueDelete(QueueHandle_t queue);
int xTaskCreateWithCaps(void (*entry)(void *), const char *name, unsigned stack,
                        void *context, unsigned priority, TaskHandle_t *task, unsigned caps);
void vTaskDeleteWithCaps(TaskHandle_t task);
void vTaskSuspend(TaskHandle_t task);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
void xTaskNotifyGive(TaskHandle_t task);
unsigned ulTaskNotifyTake(int clear, TickType_t ticks);
