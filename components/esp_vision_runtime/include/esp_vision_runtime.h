/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_runtime.h
 * @brief Runtime lifecycle, model management, input admission and result delivery.
 *
 * Call these APIs from FreeRTOS task context. Synchronous management commands
 * run on the executor and return ESP_VISION_RUN_BUSY if invoked by the worker
 * or during an input release callback. Keep the handle alive for all API calls.
 */
#pragma once
#include "esp_vision_runtime_types.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct esp_vision_runtime esp_vision_runtime_t;
typedef enum {
    ESP_VISION_RUNTIME_IDLE = 0,
    ESP_VISION_RUNTIME_RUNNING,
    ESP_VISION_RUNTIME_CLOSED,
} esp_vision_runtime_state_t;
typedef struct {
    uint32_t epoch;
    uint32_t needs_init;
} esp_vision_runtime_binding_t;

/**
 * @brief Create an idle Runtime with one FreeRTOS worker and fixed-capacity pools.
 *
 * The component supplies allocation and locking. The configuration is consumed
 * during this call and may be discarded after it returns.
 *
 * @param[in] config Required queue, completion and memory limits.
 * @return New Runtime handle on success, or NULL if the configuration is invalid
 *         or a pool, synchronization primitive or worker could not be created.
 */
esp_vision_runtime_t *esp_vision_runtime_create(const esp_vision_runtime_config_t *config);

/**
 * @brief Register a model definition while the Runtime is idle.
 *
 * Copies the operations table and configuration bytes. The copy does not extend
 * the lifetime of objects referenced by pointers in the configuration. Keep
 * those objects and callbacks valid until unregistration or destruction.
 *
 * @param[in] runtime Live Runtime handle.
 * @param[in] operations Model callbacks. Load, unload, run and contract are required.
 * @param[in] config Configuration bytes to copy. May be NULL if size is zero.
 * @param[in] size Number of bytes in config.
 * @param[out] id Runtime-local model ID, written only on success.
 * @retval ESP_VISION_RUN_OK The model definition was registered.
 * @retval ESP_VISION_RUN_INVALID A required argument or callback was missing.
 * @retval ESP_VISION_RUN_NO_MEMORY The configuration could not be copied.
 * @retval ESP_VISION_RUN_BUSY Runtime is not idle, the table is full or the caller cannot manage it.
 */
esp_vision_run_status_t esp_vision_runtime_register_model(esp_vision_runtime_t *runtime,
                                                          const esp_vision_model_operations_t *operations,
                                                          const void *config, size_t size, uint32_t *id);

/**
 * @brief Load a registered model on the worker and validate its execution contract.
 *
 * Runtime must be idle. Loading an already loaded model succeeds. A failed
 * load can leave cleanup pending. Retry unload before trying to load it again.
 *
 * @param[in] runtime Live Runtime handle.
 * @param[in] id Registered model ID.
 * @return ESP_VISION_RUN_OK on success, ESP_VISION_RUN_INVALID for an unknown ID
 *         or invalid model contract, ESP_VISION_RUN_BUSY if loading is unavailable,
 *         or the error returned by the model loader.
 */
esp_vision_run_status_t esp_vision_runtime_load_model(esp_vision_runtime_t *runtime, uint32_t id);

/**
 * @brief Unload a registered model while keeping its definition.
 *
 * Runtime must be idle. A failed cleanup leaves the model unavailable for
 * execution and retains its cleanup responsibility for a retry.
 *
 * @param[in] runtime Live Runtime handle.
 * @param[in] id Registered model ID.
 * @return ESP_VISION_RUN_OK on success or if already unloaded,
 *         ESP_VISION_RUN_INVALID for an unknown ID, ESP_VISION_RUN_BUSY if
 *         unloading is unavailable, or the model cleanup error.
 */
esp_vision_run_status_t esp_vision_runtime_unload_model(esp_vision_runtime_t *runtime, uint32_t id);

/**
 * @brief Unload a model and remove its registered definition while idle.
 *
 * A failed unload retains the definition so cleanup can be retried.
 *
 * @param[in] runtime Live Runtime handle.
 * @param[in] id Registered model ID. The ID may be reused after success.
 * @return ESP_VISION_RUN_OK on success, ESP_VISION_RUN_INVALID for an unknown ID,
 *         ESP_VISION_RUN_BUSY if removal is unavailable, or the model cleanup error.
 */
esp_vision_run_status_t esp_vision_runtime_unregister_model(esp_vision_runtime_t *runtime, uint32_t id);

/**
 * @brief Start a plan from the idle state and wait for its source to be ready.
 *
 * Runtime copies the plan and source descriptors. Keep objects referenced by
 * their callbacks and contexts alive through stop and source draining.
 * On startup failure Runtime attempts to stop and drain the source. If cleanup
 * also fails, Runtime retains the draining state and rejects input. Retry
 * esp_vision_runtime_stop() before attempting to start again.
 *
 * @param[in] runtime Live Runtime handle.
 * @param[in] source Required source descriptor. Pass a zero-initialized
 *                   descriptor for application-supplied one-shot input.
 * @param[in] plan Required plan referencing loaded models.
 * @param[out] binding Active epoch and stages that need initialization, written on success.
 * @return ESP_VISION_RUN_OK on success, or an admission, plan validation,
 *         startup or cleanup error.
 */
esp_vision_run_status_t esp_vision_runtime_start(esp_vision_runtime_t *runtime,
                                                 const esp_vision_runtime_source_t *source,
                                                 const esp_vision_runtime_plan_t *plan,
                                                 esp_vision_runtime_binding_t *binding);

/**
 * @brief Stop input admission and drain the plan before returning to idle.
 *
 * Cancels unfinished jobs, waits for any running model call, releases Runtime's
 * input borrows and waits for the source to quiesce. Job completions remain
 * available to dispatch. Tracking state is discarded on success. On cleanup
 * failure admission stays closed and Runtime retains the resources for a retry.
 *
 * @param[in] runtime Live Runtime handle.
 * @return ESP_VISION_RUN_OK when stopped, ESP_VISION_RUN_BUSY when stop is
 *         unavailable, or the error returned by model state cleanup.
 */
esp_vision_run_status_t esp_vision_runtime_stop(esp_vision_runtime_t *runtime);

/**
 * @brief Permanently close an idle Runtime.
 *
 * Dispatch retained job completions before calling esp_vision_runtime_destroy().
 *
 * @param[in] runtime Live Runtime handle.
 * @retval ESP_VISION_RUN_OK The Runtime is closed.
 * @retval ESP_VISION_RUN_BUSY The Runtime cannot be closed in its current state or from this caller.
 */
esp_vision_run_status_t esp_vision_runtime_close(esp_vision_runtime_t *runtime);

/**
 * @brief Read the state of the last completed lifecycle operation.
 *
 * Other calls still check admission atomically. This snapshot confers no
 * reservation and may not reflect a start, stop or cleanup in progress.
 *
 * @param[in] runtime Live Runtime handle.
 * @return Current published lifecycle state.
 */
esp_vision_runtime_state_t esp_vision_runtime_get_state(esp_vision_runtime_t *runtime);

/**
 * @brief Queue a one-shot job using the active plan.
 *
 * On success Runtime copies the input descriptor and borrows immutable
 * storage, tensor descriptors and release context until input.release.
 * The release callback may run before this call returns. On failure the
 * caller retains the input and Runtime does not call input.release.
 *
 * @param[in] runtime Live Runtime handle.
 * @param[in] input Input descriptor. Stateful jobs require an input seed.
 * @param[in] cookie Optional application pointer returned unchanged in the completion.
 * @param[out] id Request ID, written only on successful admission.
 * @retval ESP_VISION_RUN_OK The job was queued.
 * @retval ESP_VISION_RUN_INVALID The descriptor, seed or ID output is invalid.
 * @retval ESP_VISION_RUN_BUSY Admission is closed, the epoch is stale or no slot is available.
 * @retval ESP_VISION_RUN_UNSUPPORTED The active plan does not accept the input kind.
 * @retval ESP_VISION_RUN_NOT_READY A stateful stage requires a seed.
 */
esp_vision_run_status_t esp_vision_runtime_submit(esp_vision_runtime_t *runtime,
                                                  const esp_vision_input_t *input, void *cookie,
                                                  esp_vision_request_id_t *id);

/**
 * @brief Offer the latest continuous input for the active epoch.
 *
 * On success the input borrow follows the same rules as
 * esp_vision_runtime_submit(). A newer offer may release a pending input
 * without running it or generating a completion. Executed offers produce
 * completions with origin ESP_VISION_COMPLETION_OFFER.
 *
 * @param[in] runtime Live Runtime handle.
 * @param[in] epoch Binding epoch returned by start.
 * @param[in] input Input descriptor. A nonzero source_epoch must match epoch.
 * @retval ESP_VISION_RUN_OK The input was accepted.
 * @retval ESP_VISION_RUN_INVALID The input descriptor is invalid.
 * @retval ESP_VISION_RUN_NOT_READY Admission is closed or the epoch is stale.
 * @retval ESP_VISION_RUN_UNSUPPORTED The active plan does not accept the input kind.
 */
esp_vision_run_status_t esp_vision_runtime_offer(esp_vision_runtime_t *runtime,
                                                 uint32_t epoch, const esp_vision_input_t *input);

/**
 * @brief Set a pending seed for a stateful stage of the continuous plan.
 *
 * Runtime copies the region. A newer seed replaces an unconsumed seed for the
 * same stage. One-shot jobs use their own input seed.
 *
 * @param[in] runtime Live Runtime handle.
 * @param[in] epoch Binding epoch returned by start.
 * @param[in] stage Zero-based stage index in the active plan.
 * @param[in] region Seed region in input image coordinates.
 * @retval ESP_VISION_RUN_OK The seed was recorded.
 * @retval ESP_VISION_RUN_INVALID The region is invalid.
 * @retval ESP_VISION_RUN_NOT_READY The epoch or stage cannot accept a seed.
 */
esp_vision_run_status_t esp_vision_runtime_seed(esp_vision_runtime_t *runtime,
                                                uint32_t epoch, size_t stage, const esp_vision_region_t *region);

/**
 * @brief Request cooperative cancellation of a retained request.
 *
 * Cancellation does not interrupt a synchronous model call. A queued or
 * running job is marked for cancellation. If the completion is already ready
 * or being dispatched, the call succeeds without changing it.
 *
 * @param[in] runtime Live Runtime handle.
 * @param[in] id Request ID.
 * @retval ESP_VISION_RUN_OK The request was found.
 * @retval ESP_VISION_RUN_INVALID No retained request matches id.
 */
esp_vision_run_status_t esp_vision_runtime_cancel(esp_vision_runtime_t *runtime,
                                                  esp_vision_request_id_t id);

/**
 * @brief Deliver at most one job completion to the application.
 *
 * Use a single application consumer. The callback runs on the calling task
 * outside Runtime locks. The completion, stage records and result bytes are
 * borrowed only until the callback returns. Copy anything needed afterward.
 * Start, stop and close return their status synchronously.
 *
 * @param[in] runtime Live Runtime handle.
 * @param[in] callback Required handler for submitted jobs and executed offers.
 * @param[in] context Optional application pointer passed to callback.
 * @return true if the callback ran, false if no job was delivered.
 */
bool esp_vision_runtime_dispatch(esp_vision_runtime_t *runtime,
                                 void (*callback)(const esp_vision_runtime_completion_t *, void *), void *context);

/**
 * @brief Destroy a closed Runtime and free its models, pools, worker and locks.
 *
 * Drain all results and wait for callbacks and concurrent API calls to finish
 * before destroying the handle. If cleanup fails the handle remains alive
 * and destruction may be retried.
 *
 * @param[in] runtime Closed Runtime handle. Invalid after successful destruction.
 * @return ESP_VISION_RUN_OK on success, ESP_VISION_RUN_BUSY if destruction
 *         is unavailable, or the error returned by model cleanup.
 */
esp_vision_run_status_t esp_vision_runtime_destroy(esp_vision_runtime_t *runtime);

#ifdef __cplusplus
}
#endif
