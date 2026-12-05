/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "esp_vision_runtime.h"
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>
#include <stdio.h>
#include <sched.h>

void runtime_rtos_observe_wait(atomic_bool *waited);

typedef struct {
    esp_vision_runtime_t *runtime;
    atomic_bool entered, resume, stopping, stopped;
    atomic_bool source_draining, source_quiet;
    atomic_int released, backend_calls;
    int callbacks, expected_returns;
    bool fail_start;
} fixture_t;
static esp_vision_run_status_t load(const void *config, size_t size, void **instance)
{
    assert(size == sizeof(fixture_t *));
    memcpy(instance, config, size);
    return ESP_VISION_RUN_OK;
}
static esp_vision_run_status_t unload(void **instance)
{
    assert(instance);
    *instance = NULL;
    return ESP_VISION_RUN_OK;
}
static esp_vision_model_contract_t contract(void *instance)
{
    (void)instance;
    return (esp_vision_model_contract_t) {
        .input_kinds = 1u << ESP_VISION_INPUT_GRAY8, .result_kind = ESP_VISION_RESULT_TENSORS
    };
}
static esp_vision_run_status_t run(void *instance, void *state, const esp_vision_input_t *input,
                                   const esp_vision_region_t *region, const esp_vision_model_parameters_t *parameters, esp_vision_output_t *output)
{
    fixture_t *f = instance;
    (void)state;
    (void)input;
    (void)region;
    (void)parameters;
    (void)output;
    atomic_fetch_add(&f->backend_calls, 1);
    atomic_store(&f->entered, true);
    while (!atomic_load(&f->resume)) {
        sched_yield();
    }
    return ESP_VISION_RUN_OK;
}
static esp_vision_run_status_t start_source(void *context, uint32_t epoch)
{
    fixture_t *f = context;
    assert(epoch);
    // A synchronous call from the worker fails instead of deadlocking.
    assert(esp_vision_runtime_stop(f->runtime) == ESP_VISION_RUN_BUSY);
    return f->fail_start ? ESP_VISION_RUN_FAILED : ESP_VISION_RUN_OK;
}
static void release(void *context)
{
    atomic_fetch_add(&((fixture_t *)context)->released, 1);
}
static void result(const esp_vision_runtime_completion_t *completion, void *context)
{
    fixture_t *f = context;
    assert(completion->cookie == f);
    assert(atomic_load(&f->released) == 1);
    ++f->callbacks;
}
static void *stop_thread(void *context)
{
    fixture_t *f = context;
    runtime_rtos_observe_wait(&f->stopping);
    assert(esp_vision_runtime_stop(f->runtime) == ESP_VISION_RUN_OK);
    assert(atomic_load(&f->released) == f->expected_returns);
    atomic_store(&f->stopped, true);
    return NULL;
}

static esp_vision_runtime_plan_t setup(fixture_t *f, size_t completion_count)
{
    esp_vision_runtime_config_t config = {.queue_depth = 2, .completion_count = completion_count, .max_calls = 1, .result_bytes = 32};
    f->runtime = esp_vision_runtime_create(&config);
    assert(f->runtime && esp_vision_runtime_get_state(f->runtime) == ESP_VISION_RUNTIME_IDLE);
    esp_vision_model_operations_t operations = {.load = load, .unload = unload, .contract = contract, .run = run};
    uint32_t id;
    assert(esp_vision_runtime_register_model(f->runtime, &operations, &f, sizeof(f), &id) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_load_model(f->runtime, id) == ESP_VISION_RUN_OK);
    return (esp_vision_runtime_plan_t) {
        .stage_count = 1, .stages = {{.model = id, .input_stage = -1, .max_targets = 1, .output_bytes = 32}}
    };
}

static void test_synchronous_lifecycle(void)
{
    for (int cycle = 0; cycle < 20; ++cycle) {
        fixture_t f = {.expected_returns = 1};
        esp_vision_runtime_plan_t plan = setup(&f, 2);
        esp_vision_runtime_source_t source = {.start = start_source, .context = &f};
        esp_vision_runtime_binding_t binding;
        f.fail_start = true;
        assert(esp_vision_runtime_start(f.runtime, &source, &plan, &binding) == ESP_VISION_RUN_FAILED);
        assert(esp_vision_runtime_get_state(f.runtime) == ESP_VISION_RUNTIME_IDLE);
        f.fail_start = false;
        assert(esp_vision_runtime_start(f.runtime, &source, &plan, &binding) == ESP_VISION_RUN_OK);
        assert(esp_vision_runtime_get_state(f.runtime) == ESP_VISION_RUNTIME_RUNNING);
        assert(!esp_vision_runtime_dispatch(f.runtime, result, &f));
        assert(esp_vision_runtime_start(f.runtime, &source, &plan, &binding) == ESP_VISION_RUN_BUSY);
        assert(esp_vision_runtime_close(f.runtime) == ESP_VISION_RUN_BUSY);
        uint8_t pixels[4] = {0};
        esp_vision_input_t input = {.data = pixels, .bytes = 4, .kind = ESP_VISION_INPUT_GRAY8,
                                    .width = 2, .height = 2, .stride = 2, .release = release, .release_context = &f
                                   };
        esp_vision_request_id_t job;
        assert(esp_vision_runtime_submit(f.runtime, &input, &f, &job) == ESP_VISION_RUN_OK);
        while (!atomic_load(&f.entered)) {
            sched_yield();
        }
        pthread_t stopper;
        assert(!pthread_create(&stopper, NULL, stop_thread, &f));
        while (!atomic_load(&f.stopping)) {
            sched_yield();
        }
        // stop cannot return while the backend still owns input.
        assert(!atomic_load(&f.stopped) && !atomic_load(&f.released));
        assert(esp_vision_runtime_get_state(f.runtime) == ESP_VISION_RUNTIME_RUNNING);
        atomic_store(&f.resume, true);
        while (!atomic_load(&f.stopped)) {
            // Concurrent dispatch must never steal a synchronous control result.
            esp_vision_runtime_dispatch(f.runtime, result, &f);
            sched_yield();
        }
        assert(!pthread_join(stopper, NULL));
        assert(esp_vision_runtime_get_state(f.runtime) == ESP_VISION_RUNTIME_IDLE);
        uint32_t previous = binding.epoch;
        assert(esp_vision_runtime_start(f.runtime, &source, &plan, &binding) == ESP_VISION_RUN_OK);
        assert(binding.epoch != previous);
        input.source_epoch = previous;
        assert(esp_vision_runtime_offer(f.runtime, previous, &input) == ESP_VISION_RUN_NOT_READY);
        assert(esp_vision_runtime_offer(f.runtime, binding.epoch, &input) == ESP_VISION_RUN_NOT_READY);
        assert(esp_vision_runtime_stop(f.runtime) == ESP_VISION_RUN_OK);
        assert(atomic_load(&f.released) == 1 && atomic_load(&f.backend_calls) == 1);
        assert(esp_vision_runtime_close(f.runtime) == ESP_VISION_RUN_OK);
        assert(esp_vision_runtime_get_state(f.runtime) == ESP_VISION_RUNTIME_CLOSED);
        while (esp_vision_runtime_dispatch(f.runtime, result, &f)) {}
        assert(f.callbacks == 1);
        assert(esp_vision_runtime_destroy(f.runtime) == ESP_VISION_RUN_OK);
    }
    puts("public Runtime API: 20 synchronous lifecycle/concurrent-dispatch cycles passed");
}

typedef struct {
    uint8_t pixels[4];
    fixture_t *fixture;
    const esp_vision_input_t *next_offer;
    esp_vision_request_id_t id;
    uint32_t epoch;
    atomic_int returned;
    bool try_stop, completed;
} input_probe_t;

static void return_probed_input(void *context)
{
    input_probe_t *probe = context;
    if (probe->next_offer) {
        assert(esp_vision_runtime_offer(probe->fixture->runtime, probe->epoch, probe->next_offer) == ESP_VISION_RUN_OK);
    }
    if (probe->try_stop) {
        assert(esp_vision_runtime_stop(probe->fixture->runtime) == ESP_VISION_RUN_BUSY);
    }
    assert(atomic_fetch_add(&probe->returned, 1) == 0);
    atomic_fetch_add(&probe->fixture->released, 1);
}

static esp_vision_input_t probed_input(input_probe_t *probe, uint32_t epoch)
{
    return (esp_vision_input_t) {
        .data = probe->pixels, .bytes = sizeof(probe->pixels), .kind = ESP_VISION_INPUT_GRAY8,
        .width = 2, .height = 2, .stride = 2, .source_epoch = epoch,
        .release = return_probed_input, .release_context = probe
    };
}

typedef struct {
    uint32_t epoch;
    esp_vision_run_status_t status;
    unsigned count;
} result_probe_t;

static void probe_result(const esp_vision_runtime_completion_t *completion, void *context)
{
    result_probe_t *expected = context;
    input_probe_t *input = completion->cookie;
    assert(input && input->id == completion->id && !input->completed);
    assert(atomic_load(&input->returned) == 1);
    assert(completion->source_epoch == expected->epoch && completion->status == expected->status);
    input->completed = true;
    ++expected->count;
}

static bool source_quiescent(void *context)
{
    fixture_t *f = context;
    atomic_store(&f->source_draining, true);
    while (!atomic_load(&f->source_quiet)) {
        sched_yield();
    }
    return true;
}

typedef struct {
    esp_vision_runtime_t *runtime;
    const esp_vision_runtime_source_t *source;
    const esp_vision_runtime_plan_t *plan;
    esp_vision_runtime_binding_t binding;
    atomic_bool waiting, completed;
} restart_t;

static void *restart_thread(void *context)
{
    restart_t *restart = context;
    runtime_rtos_observe_wait(&restart->waiting);
    assert(esp_vision_runtime_start(restart->runtime, restart->source, restart->plan, &restart->binding) == ESP_VISION_RUN_OK);
    atomic_store(&restart->completed, true);
    return NULL;
}

static void test_full_queue_stop_serializes_restart(void)
{
    enum { ACTIVE, QUEUED_A, QUEUED_B, DISPLACED_A, DISPLACED_B, LATEST, REJECTED, FRESH, INPUT_COUNT };
    fixture_t f = {.expected_returns = 6};
    // Keep a completion slot free so BUSY proves that the job queue is full.
    esp_vision_runtime_plan_t plan = setup(&f, 4);
    esp_vision_runtime_source_t source = {.start = start_source, .quiescent = source_quiescent, .context = &f};
    esp_vision_runtime_binding_t binding;
    assert(esp_vision_runtime_start(f.runtime, &source, &plan, &binding) == ESP_VISION_RUN_OK);
    input_probe_t probes[INPUT_COUNT] = {0};
    esp_vision_input_t inputs[INPUT_COUNT];
    for (size_t i = 0; i < INPUT_COUNT; ++i) {
        probes[i].fixture = &f;
        inputs[i] = probed_input(&probes[i], binding.epoch);
    }

    assert(esp_vision_runtime_submit(f.runtime, &inputs[ACTIVE], &probes[ACTIVE], &probes[ACTIVE].id) == ESP_VISION_RUN_OK);
    while (!atomic_load(&f.entered)) {
        sched_yield();
    }
    for (size_t i = QUEUED_A; i <= QUEUED_B; ++i) {
        assert(esp_vision_runtime_submit(f.runtime, &inputs[i], &probes[i], &probes[i].id) == ESP_VISION_RUN_OK);
    }
    assert(esp_vision_runtime_submit(f.runtime, &inputs[REJECTED], &probes[REJECTED], &probes[REJECTED].id) == ESP_VISION_RUN_BUSY);

    // Returning A offers the latest frame, displacing B on the same task.
    // Both the inner and outer release callbacks must reject synchronous stop.
    probes[DISPLACED_A].next_offer = &inputs[LATEST];
    probes[DISPLACED_A].epoch = binding.epoch;
    probes[DISPLACED_A].try_stop = true;
    probes[DISPLACED_B].try_stop = true;
    assert(esp_vision_runtime_offer(f.runtime, binding.epoch, &inputs[DISPLACED_A]) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_offer(f.runtime, binding.epoch, &inputs[DISPLACED_B]) == ESP_VISION_RUN_OK);
    assert(atomic_load(&probes[DISPLACED_A].returned) == 1 && atomic_load(&probes[DISPLACED_B].returned) == 1);
    assert(atomic_load(&f.released) == 2);

    pthread_t stopper, competing_start;
    assert(!pthread_create(&stopper, NULL, stop_thread, &f));
    while (!atomic_load(&f.stopping)) {
        sched_yield();
    }
    assert(!atomic_load(&f.stopped) && atomic_load(&f.released) == 2);
    atomic_store(&f.resume, true);
    while (!atomic_load(&f.source_draining)) {
        sched_yield();
    }
    restart_t restart = {.runtime = f.runtime, .source = &source, .plan = &plan};
    assert(!pthread_create(&competing_start, NULL, restart_thread, &restart));
    while (!atomic_load(&restart.waiting)) {
        sched_yield();
    }
    assert(!atomic_load(&restart.completed) && !atomic_load(&f.stopped));
    assert(esp_vision_runtime_get_state(f.runtime) == ESP_VISION_RUNTIME_RUNNING);
    assert(esp_vision_runtime_submit(f.runtime, &inputs[REJECTED], &probes[REJECTED], &probes[REJECTED].id) == ESP_VISION_RUN_BUSY);
    assert(esp_vision_runtime_offer(f.runtime, binding.epoch, &inputs[REJECTED]) == ESP_VISION_RUN_NOT_READY);
    assert(probes[REJECTED].id == 0 && atomic_load(&probes[REJECTED].returned) == 0);
    assert(atomic_load(&f.backend_calls) == 1);
    for (size_t i = ACTIVE; i <= LATEST; ++i) {
        assert(atomic_load(&probes[i].returned) == 1);
    }

    atomic_store(&f.source_quiet, true);
    assert(!pthread_join(stopper, NULL));
    assert(!pthread_join(competing_start, NULL));
    assert(atomic_load(&f.stopped) && atomic_load(&restart.completed));
    assert(restart.binding.epoch && restart.binding.epoch != binding.epoch);
    assert(esp_vision_runtime_get_state(f.runtime) == ESP_VISION_RUNTIME_RUNNING);
    assert(esp_vision_runtime_offer(f.runtime, binding.epoch, &inputs[REJECTED]) == ESP_VISION_RUN_NOT_READY);
    assert(atomic_load(&probes[REJECTED].returned) == 0);

    result_probe_t old_results = {.epoch = binding.epoch, .status = ESP_VISION_RUN_CANCELLED};
    while (esp_vision_runtime_dispatch(f.runtime, probe_result, &old_results)) {}
    assert(old_results.count == 3);
    for (size_t i = ACTIVE; i <= QUEUED_B; ++i) {
        assert(probes[i].completed);
    }
    inputs[FRESH].source_epoch = restart.binding.epoch;
    assert(esp_vision_runtime_submit(f.runtime, &inputs[FRESH], &probes[FRESH], &probes[FRESH].id) == ESP_VISION_RUN_OK);
    result_probe_t new_result = {.epoch = restart.binding.epoch, .status = ESP_VISION_RUN_OK};
    while (!esp_vision_runtime_dispatch(f.runtime, probe_result, &new_result)) {
        sched_yield();
    }
    assert(new_result.count == 1 && probes[FRESH].completed && atomic_load(&f.backend_calls) == 2);
    assert(esp_vision_runtime_stop(f.runtime) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_close(f.runtime) == ESP_VISION_RUN_OK);
    assert(!esp_vision_runtime_dispatch(f.runtime, probe_result, &new_result));
    assert(esp_vision_runtime_destroy(f.runtime) == ESP_VISION_RUN_OK);
    assert(atomic_load(&f.released) == 7);
    puts("public Runtime API: full queue, reentrant offer replacement, and competing STOP/START passed");
}

int main(void)
{
    test_synchronous_lifecycle();
    test_full_queue_stop_serializes_restart();
    return 0;
}
