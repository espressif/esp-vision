/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef MEDIA_TEST_FREERTOS_H
#define MEDIA_TEST_FREERTOS_H

#include <stddef.h>
#include <stdint.h>

typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef uint32_t TickType_t;
/* ESP-IDF reports stack depth/high-water in bytes. */
typedef uint8_t StackType_t;
typedef uint32_t configSTACK_DEPTH_TYPE;

#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdFAIL 0
#define portMAX_DELAY UINT32_MAX
#define portTICK_PERIOD_MS 1U
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define configMAX_PRIORITIES 25U
#define configMINIMAL_STACK_SIZE 1024U
#define tskIDLE_PRIORITY 0U
#define configTASK_NOTIFICATION_ARRAY_ENTRIES 1U
#define configNUMBER_OF_CORES 2U
#define taskYIELD() do { } while (0)

#endif
