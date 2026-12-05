/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_vision_runtime.h"
#include "vision_runtime_internal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/idf_additions.h"
#include "soc/soc_caps.h"
#include "runtime_heap.h"
#include <stdlib.h>

typedef enum { REGISTER, LOAD, UNLOAD, UNREGISTER, START, STOP, CLOSE, DESTROY } command_kind_t;
typedef struct {
    command_kind_t kind;
    const esp_vision_model_operations_t *operations;
    const void *configuration;
    size_t bytes;
    uint32_t id, *registered_id;
    const esp_vision_runtime_source_t *source;
    const esp_vision_runtime_plan_t *plan;
    esp_vision_runtime_binding_t *binding;
} command_t;
typedef struct offer_release_scope {
    TaskHandle_t task;
    struct offer_release_scope *next;
} offer_release_scope_t;

struct esp_vision_runtime {
    esp_vision_runtime_core_t *runtime;
    esp_vision_runtime_state_t state;
    SemaphoreHandle_t mutex, caller, completed, exited;
    QueueHandle_t commands;
    esp_vision_run_status_t status;
    TaskHandle_t task;
    offer_release_scope_t *offer_releases;
};
static void lock(void *context)
{
    esp_vision_runtime_t *w = context;
    xSemaphoreTake(w->mutex, portMAX_DELAY);
}
static void unlock(void *context)
{
    esp_vision_runtime_t *w = context;
    xSemaphoreGive(w->mutex);
}
static void release_replaced_offer(const esp_vision_input_t *input, void *context)
{
    esp_vision_runtime_t *w = context;
    // The producer owns this scope until the callback returns. It may nest
    // another offer or overlap a replacement from another producer.
    offer_release_scope_t scope = {.task = xTaskGetCurrentTaskHandle()};
    lock(w);
    scope.next = w->offer_releases;
    w->offer_releases = &scope;
    unlock(w);

    input->release(input->release_context);

    lock(w);
    offer_release_scope_t **entry = &w->offer_releases;
    while (*entry != &scope) {
        entry = &(*entry)->next;
    }
    *entry = scope.next;
    unlock(w);
}
static void wake(void *context)
{
    esp_vision_runtime_t *w = context;
    if (w->task) {
        xTaskNotifyGive(w->task);
    }
}
static esp_vision_run_status_t lifecycle(esp_vision_runtime_t *w, const command_t *command)
{
    esp_vision_request_id_t id;
    esp_vision_run_status_t status;
    if (command->kind == START) {
        status = esp_vision_runtime_core_bind(w->runtime, command->source, command->plan, &id);
    } else if (command->kind == STOP) {
        status = esp_vision_runtime_core_stop(w->runtime, &id);
    } else {
        status = esp_vision_runtime_core_close(w->runtime, &id);
    }
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }
    esp_vision_runtime_completion_t completion;
    while (!esp_vision_runtime_core_take_control(w->runtime, &completion)) {
        if (!esp_vision_runtime_core_step(w->runtime)) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10) ? pdMS_TO_TICKS(10) : 1);
        } else {
            taskYIELD();
        }
    }
    if (completion.status == ESP_VISION_RUN_OK) {
        lock(w);
        w->state = command->kind == START ? ESP_VISION_RUNTIME_RUNNING :
                   command->kind == STOP ? ESP_VISION_RUNTIME_IDLE : ESP_VISION_RUNTIME_CLOSED;
        unlock(w);
        if (command->kind == START) {
            *command->binding = (esp_vision_runtime_binding_t) {
                .epoch = completion.source_epoch, .needs_init = completion.needs_init
            };
        }
    }
    return completion.status;
}
static void execute(void *context)
{
    esp_vision_runtime_t *w = context;
    for (;;) {
        command_t command;
        if (xQueueReceive(w->commands, &command, 0) == pdTRUE) {
            switch (command.kind) {
            case REGISTER:
                w->status = esp_vision_runtime_core_register_model(w->runtime, command.operations,
                                                                   command.configuration, command.bytes, command.registered_id);
                break;
            case LOAD:
                w->status = esp_vision_runtime_core_load_model(w->runtime, command.id);
                break;
            case UNLOAD:
                w->status = esp_vision_runtime_core_unload_model(w->runtime, command.id);
                break;
            case UNREGISTER:
                w->status = esp_vision_runtime_core_unregister_model(w->runtime, command.id);
                break;
            case START:
            case STOP:
            case CLOSE:
                w->status = lifecycle(w, &command);
                break;
            case DESTROY:
                w->status = esp_vision_runtime_core_destroy(w->runtime);
                break;
            }
            bool exiting = command.kind == DESTROY && w->status == ESP_VISION_RUN_OK;
            xSemaphoreGive(w->completed);
            if (exiting) {
                xSemaphoreGive(w->exited);
                // The caller reclaims the capability-allocated stack. Self
                // deletion would allocate another temporary cleanup task.
                for (;;) {
                    vTaskSuspend(NULL);
                }
            }
        }
        bool progress = esp_vision_runtime_core_step(w->runtime);
        if (!progress) {
            // The timeout also observes a driver's asynchronous quiescence;
            // producers and control requests normally wake us directly.
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10) ? pdMS_TO_TICKS(10) : 1);
        } else {
            taskYIELD();
        }
    }
}
static void free_worker(esp_vision_runtime_t *w)
{
    if (w->mutex) {
        vSemaphoreDelete(w->mutex);
    }
    if (w->caller) {
        vSemaphoreDelete(w->caller);
    }
    if (w->completed) {
        vSemaphoreDelete(w->completed);
    }
    if (w->commands) {
        vQueueDelete(w->commands);
    }
    if (w->exited) {
        vSemaphoreDelete(w->exited);
    }
    free(w);
}
static void discard(const esp_vision_runtime_completion_t *completion, void *context)
{
    (void)completion;
    (void)context;
}
static void *allocate(size_t bytes, void *context)
{
    (void)context;
    return runtime_heap_alloc(bytes, 0, bytes >= 1024);
}
static void deallocate(void *pointer, void *context)
{
    (void)context;
    heap_caps_free(pointer);
}
esp_vision_runtime_t *esp_vision_runtime_create(const esp_vision_runtime_config_t *config)
{
    if (!config) {
        return NULL;
    }
    esp_vision_runtime_t *w = calloc(1, sizeof(*w));
    if (!w) {
        return NULL;
    }
    w->mutex = xSemaphoreCreateMutex();
    w->caller = xSemaphoreCreateMutex();
    w->completed = xSemaphoreCreateBinary();
    w->commands = xQueueCreate(1, sizeof(command_t));
    w->exited = xSemaphoreCreateBinary();
    if (!w->mutex || !w->caller || !w->completed || !w->commands || !w->exited) {
        free_worker(w);
        return NULL;
    }
    esp_vision_runtime_core_config_t native = {
        .queue_depth = config->queue_depth, .completion_count = config->completion_count,
        .max_calls = config->max_calls, .result_bytes = config->result_bytes,
        .state_bytes = config->state_bytes
    };
    native.lock = lock;
    native.unlock = unlock;
    native.wake = wake;
    native.release_replaced_offer = release_replaced_offer;
    native.context = w;
    native.allocate = allocate;
    native.deallocate = deallocate;
    w->runtime = esp_vision_runtime_core_create(&native);
    if (!w->runtime) {
        free_worker(w);
        return NULL;
    }
    // Use application priority so long postprocessing does not starve
    // completion dispatch or other application tasks on this core.
    // ESP-DL SIMD helpers also load local variables through vector instructions.
    // RTC/TCM heaps can satisfy ordinary internal stack allocation on P4 but
    // cannot service those 128-bit accesses. Never fall back to such a stack.
    UBaseType_t stack_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
#if SOC_SIMD_INSTRUCTION_SUPPORTED
    // Internal DMA RAM supports SIMD on these targets. Request DMA rather than
    // SIMD: IDF 5.5 re-registers its internal DMA reserve without the SIMD bit.
    stack_caps |= MALLOC_CAP_DMA;
#endif
    if (xTaskCreateWithCaps(execute, "vision_runtime", 8192, w, tskIDLE_PRIORITY + 1, &w->task, stack_caps) != pdPASS) {
        esp_vision_request_id_t id;
        esp_vision_runtime_core_close(w->runtime, &id);
        while (esp_vision_runtime_core_step(w->runtime)) {}
        esp_vision_runtime_completion_t completion;
        esp_vision_runtime_core_take_control(w->runtime, &completion);
        while (esp_vision_runtime_core_dispatch(w->runtime, discard, NULL)) {}
        esp_vision_runtime_core_destroy(w->runtime);
        free_worker(w);
        return NULL;
    }
    return w;
}
static esp_vision_run_status_t invoke(esp_vision_runtime_t *w, const command_t *command)
{
    TaskHandle_t caller = xTaskGetCurrentTaskHandle();
    // A producer-side release can also be part of a pending stop's drain.
    if (caller == w->task) {
        return ESP_VISION_RUN_BUSY;
    }
    lock(w);
    for (offer_release_scope_t *scope = w->offer_releases; scope; scope = scope->next) {
        if (scope->task == caller) {
            unlock(w);
            return ESP_VISION_RUN_BUSY;
        }
    }
    unlock(w);
    xSemaphoreTake(w->caller, portMAX_DELAY);
    xQueueSend(w->commands, command, portMAX_DELAY);
    wake(w);
    xSemaphoreTake(w->completed, portMAX_DELAY);
    esp_vision_run_status_t status = w->status;
    xSemaphoreGive(w->caller);
    return status;
}
esp_vision_run_status_t esp_vision_runtime_register_model(esp_vision_runtime_t *w,
                                                          const esp_vision_model_operations_t *ops, const void *config, size_t bytes, uint32_t *id)
{
    command_t command = {.kind = REGISTER, .operations = ops, .configuration = config, .bytes = bytes, .registered_id = id};
    return invoke(w, &command);
}
esp_vision_run_status_t esp_vision_runtime_load_model(esp_vision_runtime_t *w, uint32_t id)
{
    command_t command = {.kind = LOAD, .id = id};
    return invoke(w, &command);
}
esp_vision_run_status_t esp_vision_runtime_unload_model(esp_vision_runtime_t *w, uint32_t id)
{
    command_t command = {.kind = UNLOAD, .id = id};
    return invoke(w, &command);
}
esp_vision_run_status_t esp_vision_runtime_unregister_model(esp_vision_runtime_t *w, uint32_t id)
{
    command_t command = {.kind = UNREGISTER, .id = id};
    return invoke(w, &command);
}
esp_vision_run_status_t esp_vision_runtime_destroy(esp_vision_runtime_t *w)
{
    command_t command = {.kind = DESTROY};
    esp_vision_run_status_t result = invoke(w, &command);
    if (result != ESP_VISION_RUN_OK) {
        return result;
    }
    xSemaphoreTake(w->exited, portMAX_DELAY);
    vTaskDeleteWithCaps(w->task);
    free_worker(w);
    return ESP_VISION_RUN_OK;
}

esp_vision_run_status_t esp_vision_runtime_start(esp_vision_runtime_t *w,
                                                 const esp_vision_runtime_source_t *source, const esp_vision_runtime_plan_t *plan,
                                                 esp_vision_runtime_binding_t *binding)
{
    if (!source || !plan || !binding) {
        return ESP_VISION_RUN_INVALID;
    }
    command_t command = {.kind = START, .source = source, .plan = plan, .binding = binding};
    return invoke(w, &command);
}
esp_vision_run_status_t esp_vision_runtime_stop(esp_vision_runtime_t *w)
{
    command_t command = {.kind = STOP};
    return invoke(w, &command);
}
esp_vision_run_status_t esp_vision_runtime_close(esp_vision_runtime_t *w)
{
    command_t command = {.kind = CLOSE};
    return invoke(w, &command);
}
esp_vision_runtime_state_t esp_vision_runtime_get_state(esp_vision_runtime_t *w)
{
    lock(w);
    esp_vision_runtime_state_t state = w->state;
    unlock(w);
    return state;
}
esp_vision_run_status_t esp_vision_runtime_submit(esp_vision_runtime_t *w,
                                                  const esp_vision_input_t *input, void *cookie, esp_vision_request_id_t *id)
{
    return esp_vision_runtime_core_submit(w->runtime, input, cookie, id);
}
esp_vision_run_status_t esp_vision_runtime_offer(esp_vision_runtime_t *w, uint32_t epoch,
                                                 const esp_vision_input_t *input)
{
    return esp_vision_runtime_core_offer(w->runtime, epoch, input);
}
esp_vision_run_status_t esp_vision_runtime_seed(esp_vision_runtime_t *w, uint32_t epoch,
                                                size_t stage, const esp_vision_region_t *region)
{
    return esp_vision_runtime_core_seed(w->runtime, epoch, stage, region);
}
esp_vision_run_status_t esp_vision_runtime_cancel(esp_vision_runtime_t *w, esp_vision_request_id_t id)
{
    return esp_vision_runtime_core_cancel(w->runtime, id);
}
bool esp_vision_runtime_dispatch(esp_vision_runtime_t *w,
                                 void (*callback)(const esp_vision_runtime_completion_t *, void *), void *context)
{
    return esp_vision_runtime_core_dispatch(w->runtime, callback, context);
}
