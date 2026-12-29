/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef MEDIA_TEST_FREERTOS_TASK_H
#define MEDIA_TEST_FREERTOS_TASK_H

#include "FreeRTOS.h"

typedef struct media_test_task *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);
typedef union {
    max_align_t alignment;
    unsigned char opaque[512];
} StaticTask_t;
typedef enum {
    eRunning = 0,
    eReady,
    eBlocked,
    eSuspended,
    eDeleted,
} eTaskState;

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t entry, const char *name,
                                   uint32_t stack_depth, void *argument,
                                   UBaseType_t priority, TaskHandle_t *out_task,
                                   BaseType_t core_id);
BaseType_t xTaskCreatePinnedToCoreWithCaps(TaskFunction_t entry, const char *name,
                                           configSTACK_DEPTH_TYPE stack_depth,
                                           void *argument, UBaseType_t priority,
                                           TaskHandle_t *out_task, BaseType_t core_id,
                                           UBaseType_t memory_caps);
TaskHandle_t xTaskCreateStaticPinnedToCore(TaskFunction_t entry, const char *name,
                                           configSTACK_DEPTH_TYPE stack_depth,
                                           void *argument, UBaseType_t priority,
                                           StackType_t *stack_buffer,
                                           StaticTask_t *task_buffer,
                                           BaseType_t core_id);
void vTaskDelete(TaskHandle_t task);
void vTaskDelay(TickType_t ticks);
void vTaskSuspend(TaskHandle_t task);
TickType_t xTaskGetTickCount(void);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t task);
UBaseType_t uxTaskGetStackHighWaterMark2(TaskHandle_t task);
eTaskState eTaskGetState(TaskHandle_t task);
BaseType_t xPortGetCoreID(void);
void xTaskNotifyGive(TaskHandle_t task);
uint32_t ulTaskNotifyTake(BaseType_t clear_count_on_exit, TickType_t ticks_to_wait);

#endif
