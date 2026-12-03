/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once
#include "esp_vision_runtime_types.h"
typedef struct esp_vision_runtime_core esp_vision_runtime_core_t;
// One lifecycle, shared by one-shot and continuous inputs. Only IDLE allows
// model management or bind/close. STARTING/STOPPING/CLOSING reject new control.
typedef enum {
    ESP_VISION_PHASE_IDLE = 0,
    ESP_VISION_PHASE_STARTING,
    ESP_VISION_PHASE_RUNNING,
    ESP_VISION_PHASE_STOPPING,
    ESP_VISION_PHASE_CLOSING,
    ESP_VISION_PHASE_CLOSED,
} esp_vision_runtime_phase_t;

typedef struct {
    size_t queue_depth;
    size_t completion_count;
    size_t max_calls;
    size_t result_bytes;
    size_t state_bytes;
    // Optional paired allocator hooks; NULL selects the standard C allocator.
    void *(*allocate)(size_t bytes, void *context);
    void (*deallocate)(void *pointer, void *context);
    // Context hooks may use a mutex; the API is task-context only, never ISR.
    void (*lock)(void *context);
    void (*unlock)(void *context);
    void (*wake)(void *context);
    void (*release_replaced_offer)(const esp_vision_input_t *input, void *context);
    void *context;
} esp_vision_runtime_core_config_t;

esp_vision_runtime_core_t *esp_vision_runtime_core_create(const esp_vision_runtime_core_config_t *config);
// Executor-only: no concurrent step/load/unload/register/plan changes. A caller
// may submit, offer, cancel, stop and dispatch from other task contexts.
esp_vision_run_status_t esp_vision_runtime_core_register_model(esp_vision_runtime_core_t *runtime,
                                                               const esp_vision_model_operations_t *operations, const void *config, size_t config_size,
                                                               uint32_t *model_id);
esp_vision_run_status_t esp_vision_runtime_core_load_model(esp_vision_runtime_core_t *runtime, uint32_t model_id);
esp_vision_run_status_t esp_vision_runtime_core_unload_model(esp_vision_runtime_core_t *runtime, uint32_t model_id);
esp_vision_run_status_t esp_vision_runtime_core_unregister_model(esp_vision_runtime_core_t *runtime, uint32_t model_id);
// IDLE only: copy and activate one plan. Even one-shot applications bind first
// (use a zero-initialized source). Consume the control result before another control operation.
// Switching requires STOP completion, then bind; RUNNING cannot rebind.
esp_vision_run_status_t esp_vision_runtime_core_bind(esp_vision_runtime_core_t *runtime,
                                                     const esp_vision_runtime_source_t *source, const esp_vision_runtime_plan_t *plan,
                                                     esp_vision_request_id_t *request_id);
// Transfer the input on success only. Replaced latest input is released outside
// the lock. A source epoch is returned by the successful bind completion.
esp_vision_run_status_t esp_vision_runtime_core_offer(esp_vision_runtime_core_t *runtime, uint32_t epoch,
                                                      const esp_vision_input_t *input);
// RUNNING only: use the active plan; there is no per-request plan override.
esp_vision_run_status_t esp_vision_runtime_core_submit(esp_vision_runtime_core_t *runtime,
                                                       const esp_vision_input_t *input, void *cookie,
                                                       esp_vision_request_id_t *request_id);
esp_vision_run_status_t esp_vision_runtime_core_seed(esp_vision_runtime_core_t *runtime,
                                                     uint32_t epoch, size_t stage, const esp_vision_region_t *region);
esp_vision_run_status_t esp_vision_runtime_core_cancel(esp_vision_runtime_core_t *runtime,
                                                       esp_vision_request_id_t request_id);
// RUNNING -> STOPPING -> IDLE. Cancel all queued/current jobs, return inputs,
// stop the source and await quiescence before publishing STOP. No new admissions.
esp_vision_run_status_t esp_vision_runtime_core_stop(esp_vision_runtime_core_t *runtime,
                                                     esp_vision_request_id_t *request_id);
// IDLE -> CLOSING -> CLOSED. Consume control and dispatch JOBs before destroy.
esp_vision_run_status_t esp_vision_runtime_core_close(esp_vision_runtime_core_t *runtime,
                                                      esp_vision_request_id_t *request_id);
// Locked snapshot for diagnostics; API admission is always checked atomically.
esp_vision_runtime_phase_t esp_vision_runtime_core_get_phase(esp_vision_runtime_core_t *runtime);
// Perform at most one model/initialization call or control transition. A false
// return means no immediate progress; the RTOS service waits for wake/driver poll.
bool esp_vision_runtime_core_step(esp_vision_runtime_core_t *runtime);
// Single consumer; callback is outside locks and its input is borrowed until
// return. The application dispatches from one task, outside the worker.
bool esp_vision_runtime_core_dispatch(esp_vision_runtime_core_t *runtime,
                                      void (*callback)(const esp_vision_runtime_completion_t *, void *), void *context);
// Succeeds only after close, all returns and callbacks, with no concurrent APIs.
esp_vision_run_status_t esp_vision_runtime_core_destroy(esp_vision_runtime_core_t *runtime);

// Consume only the reserved control completion; application JOBs stay queued.
bool esp_vision_runtime_core_take_control(esp_vision_runtime_core_t *runtime,
                                          esp_vision_runtime_completion_t *completion);
