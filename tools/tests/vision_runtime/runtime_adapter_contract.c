/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#define _POSIX_C_SOURCE 200809L

#include "esp_vision_runtime.h"

#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

_Static_assert(ESP_VISION_RUNTIME_IDLE == 0, "IDLE is the initial public state");
_Static_assert(ESP_VISION_RUNTIME_RUNNING == 1, "RUNNING is the only active public state");
_Static_assert(ESP_VISION_RUNTIME_CLOSED == 2, "CLOSED is the terminal public state");

typedef struct {
    uint32_t id;
    atomic_int reset_calls;
    atomic_int initialize_calls;
    atomic_int run_calls;
    atomic_int last_state;
    atomic_bool block_next_run;
    atomic_bool run_entered;
    atomic_bool resume_run;
} model_t;

typedef struct {
    model_t *model;
} model_config_t;

typedef struct {
    atomic_int calls;
} release_record_t;

typedef struct {
    int count;
    esp_vision_run_status_t status[8];
    uint32_t model_id[8];
    size_t call_count[8];
} completion_record_t;

typedef struct {
    esp_vision_runtime_t *runtime;
    atomic_bool started;
    atomic_bool done;
    esp_vision_run_status_t status;
} stop_record_t;

static uint64_t monotonic_ms(void)
{
    struct timespec now;
    assert(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
}

static bool wait_flag(const atomic_bool *flag, uint64_t timeout_ms)
{
    uint64_t deadline = monotonic_ms() + timeout_ms;
    while (!atomic_load(flag) && monotonic_ms() < deadline) {
        sched_yield();
    }
    return atomic_load(flag);
}

static esp_vision_run_status_t model_load(const void *config, size_t size, void **instance)
{
    assert(size == sizeof(model_config_t));
    model_config_t copy;
    memcpy(&copy, config, sizeof(copy));
    assert(copy.model != NULL);
    *instance = copy.model;
    return ESP_VISION_RUN_OK;
}

static esp_vision_run_status_t model_unload(void **instance)
{
    assert(instance != NULL);
    *instance = NULL;
    return ESP_VISION_RUN_OK;
}

static size_t model_state_size(void *instance)
{
    assert(instance != NULL);
    return sizeof(uint32_t);
}

static esp_vision_run_status_t model_initialize(void *instance, void *state,
                                                const esp_vision_input_t *input,
                                                const esp_vision_region_t *seed)
{
    model_t *model = instance;
    assert(input != NULL && input->data != NULL);
    assert(seed != NULL && seed->width > 0 && seed->height > 0);
    atomic_fetch_add(&model->initialize_calls, 1);
    *(uint32_t *)state = model->id * 100u;
    return ESP_VISION_RUN_OK;
}

static esp_vision_run_status_t model_reset(void *instance, void *state)
{
    model_t *model = instance;
    atomic_fetch_add(&model->reset_calls, 1);
    *(uint32_t *)state = 0;
    atomic_store(&model->last_state, 0);
    return ESP_VISION_RUN_OK;
}

static esp_vision_model_contract_t model_contract(void *instance)
{
    (void)instance;
    return (esp_vision_model_contract_t) {
        .input_kinds = 1u << ESP_VISION_INPUT_GRAY8,
        .result_kind = ESP_VISION_RESULT_TENSORS,
    };
}

static esp_vision_run_status_t model_run(void *instance, void *state,
                                         const esp_vision_input_t *input,
                                         const esp_vision_region_t *region,
                                         const esp_vision_model_parameters_t *parameters,
                                         esp_vision_output_t *output)
{
    model_t *model = instance;
    (void)parameters;
    assert(input != NULL && input->data != NULL);
    assert(region != NULL && region->width > 0 && region->height > 0);
    assert(output != NULL && output->data != NULL && output->capacity >= sizeof(esp_vision_tensor_view_t) + sizeof(model->id));
    assert(*(uint32_t *)state == model->id * 100u);

    if (atomic_exchange(&model->block_next_run, false)) {
        atomic_store(&model->run_entered, true);
        while (!atomic_load(&model->resume_run)) {
            sched_yield();
        }
    }

    *(uint32_t *)state += 1;
    atomic_store(&model->last_state, (int) * (uint32_t *)state);
    atomic_fetch_add(&model->run_calls, 1);
    esp_vision_tensor_view_t tensor = {
        .offset = sizeof(esp_vision_tensor_view_t), .bytes = sizeof(model->id),
        .shape = {1}, .rank = 1, .dtype = 'i',
    };
    memcpy(output->data, &tensor, sizeof(tensor));
    memcpy(output->data + tensor.offset, &model->id, sizeof(model->id));
    output->bytes = tensor.offset + tensor.bytes;
    output->count = 1;
    output->kind = ESP_VISION_RESULT_TENSORS;
    return ESP_VISION_RUN_OK;
}

static const esp_vision_model_operations_t MODEL_OPERATIONS = {
    .load = model_load,
    .unload = model_unload,
    .state_size = model_state_size,
    .initialize = model_initialize,
    .run = model_run,
    .reset = model_reset,
    .contract = model_contract,
};

static void return_input(void *context)
{
    release_record_t *record = context;
    atomic_fetch_add(&record->calls, 1);
}

static void record_completion(const esp_vision_runtime_completion_t *completion, void *context)
{
    completion_record_t *record = context;
    assert(record->count < (int)(sizeof(record->status) / sizeof(record->status[0])));
    int index = record->count++;
    record->status[index] = completion->status;
    record->call_count[index] = completion->call_count;
    record->model_id[index] = 0;
    if (completion->call_count && completion->calls[0].output.count == 1) {
        esp_vision_tensor_view_t tensor;
        memcpy(&tensor, completion->calls[0].output.data, sizeof(tensor));
        memcpy(&record->model_id[index], completion->calls[0].output.data + tensor.offset, sizeof(uint32_t));
    }
}

static void wait_completion(esp_vision_runtime_t *runtime, completion_record_t *record, int target)
{
    uint64_t deadline = monotonic_ms() + 5000;
    while (record->count < target && monotonic_ms() < deadline) {
        if (!esp_vision_runtime_dispatch(runtime, record_completion, record)) {
            sched_yield();
        }
    }
    assert(record->count == target);
}

static esp_vision_runtime_t *runtime_create(size_t queue_depth)
{
    const esp_vision_runtime_config_t config = {
        .queue_depth = queue_depth,
        .completion_count = 3,
        .max_calls = 1,
        .result_bytes = 128,
        .state_bytes = 64,
    };
    esp_vision_runtime_t *runtime = esp_vision_runtime_create(&config);
    assert(runtime != NULL);
    assert(esp_vision_runtime_get_state(runtime) == ESP_VISION_RUNTIME_IDLE);
    return runtime;
}

static uint32_t register_loaded_model(esp_vision_runtime_t *runtime, model_t *model)
{
    model_config_t config = {.model = model};
    uint32_t id = 0;
    assert(esp_vision_runtime_register_model(runtime, &MODEL_OPERATIONS, &config, sizeof(config), &id) == ESP_VISION_RUN_OK);
    assert(id != 0);
    assert(esp_vision_runtime_load_model(runtime, id) == ESP_VISION_RUN_OK);
    return id;
}

static esp_vision_runtime_plan_t plan_for(uint32_t id)
{
    esp_vision_runtime_plan_t plan = {.stage_count = 1};
    plan.stages[0] = (esp_vision_runtime_stage_t) {
        .model = id,
        .input_stage = -1,
        .max_targets = 1,
        .output_bytes = 64,
    };
    return plan;
}

static esp_vision_input_t make_input(release_record_t *release, uint32_t epoch)
{
    static const uint8_t pixels[] = {0, 1, 2, 3};
    return (esp_vision_input_t) {
        .data = pixels,
        .bytes = sizeof(pixels),
        .kind = ESP_VISION_INPUT_GRAY8,
        .width = 2,
        .height = 2,
        .stride = 2,
        .source_epoch = epoch,
        .release = return_input,
        .release_context = release,
    };
}

static void tracker_reset_and_model_switch(void)
{
    model_t first = {.id = 1};
    model_t second = {.id = 2};
    esp_vision_runtime_t *runtime = runtime_create(1);
    uint32_t first_id = register_loaded_model(runtime, &first);
    uint32_t second_id = register_loaded_model(runtime, &second);
    esp_vision_runtime_plan_t first_plan = plan_for(first_id);
    esp_vision_runtime_plan_t second_plan = plan_for(second_id);
    const esp_vision_runtime_source_t source = {0};
    esp_vision_runtime_binding_t binding = {0};
    completion_record_t completions = {0};
    release_record_t rejected = {0};
    release_record_t accepted_first = {0};
    release_record_t stale = {0};
    release_record_t accepted_second = {0};
    const esp_vision_region_t seed = {.x = 0, .y = 0, .width = 1, .height = 1};
    esp_vision_request_id_t request = 0;

    esp_vision_input_t input = make_input(&rejected, 0);
    assert(esp_vision_runtime_submit(runtime, &input, NULL, &request) == ESP_VISION_RUN_BUSY);
    assert(atomic_load(&rejected.calls) == 0);

    assert(esp_vision_runtime_start(runtime, &source, &first_plan, &binding) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_get_state(runtime) == ESP_VISION_RUNTIME_RUNNING);
    assert(binding.epoch != 0 && binding.needs_init == 1);
    assert(esp_vision_runtime_start(runtime, &source, &second_plan, &binding) == ESP_VISION_RUN_BUSY);
    assert(esp_vision_runtime_unload_model(runtime, first_id) == ESP_VISION_RUN_BUSY);
    assert(esp_vision_runtime_seed(runtime, binding.epoch, 0, &seed) == ESP_VISION_RUN_OK);

    uint32_t first_epoch = binding.epoch;
    input = make_input(&accepted_first, first_epoch);
    assert(esp_vision_runtime_offer(runtime, first_epoch, &input) == ESP_VISION_RUN_OK);
    wait_completion(runtime, &completions, 1);
    assert(completions.status[0] == ESP_VISION_RUN_OK);
    assert(completions.model_id[0] == first.id && completions.call_count[0] == 1);
    assert(atomic_load(&accepted_first.calls) == 1);
    assert(atomic_load(&first.initialize_calls) == 1);
    assert(atomic_load(&first.last_state) == (int)(first.id * 100u + 1u));

    assert(esp_vision_runtime_stop(runtime) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_get_state(runtime) == ESP_VISION_RUNTIME_IDLE);
    assert(atomic_load(&first.reset_calls) == 2); /* seed initialization and stop */
    assert(esp_vision_runtime_unload_model(runtime, first_id) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_unregister_model(runtime, first_id) == ESP_VISION_RUN_OK);

    assert(esp_vision_runtime_start(runtime, &source, &second_plan, &binding) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_get_state(runtime) == ESP_VISION_RUNTIME_RUNNING);
    assert(binding.epoch != 0 && binding.epoch != first_epoch && binding.needs_init == 1);
    input = make_input(&stale, first_epoch);
    assert(esp_vision_runtime_offer(runtime, first_epoch, &input) == ESP_VISION_RUN_NOT_READY);
    assert(atomic_load(&stale.calls) == 0);
    assert(esp_vision_runtime_seed(runtime, binding.epoch, 0, &seed) == ESP_VISION_RUN_OK);

    input = make_input(&accepted_second, binding.epoch);
    assert(esp_vision_runtime_offer(runtime, binding.epoch, &input) == ESP_VISION_RUN_OK);
    wait_completion(runtime, &completions, 2);
    assert(completions.status[1] == ESP_VISION_RUN_OK);
    assert(completions.model_id[1] == second.id && completions.call_count[1] == 1);
    assert(atomic_load(&accepted_second.calls) == 1);
    assert(atomic_load(&second.initialize_calls) == 1);
    assert(atomic_load(&second.last_state) == (int)(second.id * 100u + 1u));

    assert(esp_vision_runtime_stop(runtime) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_get_state(runtime) == ESP_VISION_RUNTIME_IDLE);
    assert(atomic_load(&second.reset_calls) == 2);
    assert(esp_vision_runtime_unload_model(runtime, second_id) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_unregister_model(runtime, second_id) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_close(runtime) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_get_state(runtime) == ESP_VISION_RUNTIME_CLOSED);
    assert(esp_vision_runtime_destroy(runtime) == ESP_VISION_RUN_OK);
}

static void *stop_thread(void *context)
{
    stop_record_t *record = context;
    atomic_store(&record->started, true);
    record->status = esp_vision_runtime_stop(record->runtime);
    atomic_store(&record->done, true);
    return NULL;
}

static void stop_waits_and_returns_only_accepted_inputs(void)
{
    model_t model = {.id = 7};
    atomic_store(&model.block_next_run, true);
    esp_vision_runtime_t *runtime = runtime_create(1);
    uint32_t model_id = register_loaded_model(runtime, &model);
    esp_vision_runtime_plan_t plan = plan_for(model_id);
    const esp_vision_runtime_source_t source = {0};
    esp_vision_runtime_binding_t binding = {0};
    completion_record_t completions = {0};
    release_record_t running = {0};
    release_record_t queued = {0};
    release_record_t rejected = {0};
    esp_vision_request_id_t request = 0;

    assert(esp_vision_runtime_start(runtime, &source, &plan, &binding) == ESP_VISION_RUN_OK);
    esp_vision_input_t input = make_input(&running, binding.epoch);
    input.has_seed = true;
    input.seed = (esp_vision_region_t) {
        .x = 0, .y = 0, .width = 1, .height = 1
    };
    assert(esp_vision_runtime_submit(runtime, &input, NULL, &request) == ESP_VISION_RUN_OK);
    assert(wait_flag(&model.run_entered, 5000));

    input = make_input(&queued, binding.epoch);
    input.has_seed = true;
    input.seed = (esp_vision_region_t) {
        .x = 0, .y = 0, .width = 1, .height = 1
    };
    assert(esp_vision_runtime_submit(runtime, &input, NULL, &request) == ESP_VISION_RUN_OK);
    input = make_input(&rejected, binding.epoch);
    input.has_seed = true;
    input.seed = (esp_vision_region_t) {
        .x = 0, .y = 0, .width = 1, .height = 1
    };
    assert(esp_vision_runtime_submit(runtime, &input, NULL, &request) == ESP_VISION_RUN_BUSY);
    assert(atomic_load(&running.calls) == 0);
    assert(atomic_load(&queued.calls) == 0);
    assert(atomic_load(&rejected.calls) == 0);

    stop_record_t stop = {.runtime = runtime};
    pthread_t thread;
    assert(pthread_create(&thread, NULL, stop_thread, &stop) == 0);
    assert(wait_flag(&stop.started, 1000));
    assert(!atomic_load(&stop.done));
    assert(esp_vision_runtime_get_state(runtime) == ESP_VISION_RUNTIME_RUNNING);
    assert(atomic_load(&running.calls) == 0);

    atomic_store(&model.resume_run, true);
    assert(wait_flag(&stop.done, 5000));
    assert(pthread_join(thread, NULL) == 0);
    assert(stop.status == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_get_state(runtime) == ESP_VISION_RUNTIME_IDLE);
    assert(atomic_load(&running.calls) == 1);
    assert(atomic_load(&queued.calls) == 1);
    assert(atomic_load(&rejected.calls) == 0);
    wait_completion(runtime, &completions, 2);
    assert(completions.status[0] == ESP_VISION_RUN_CANCELLED);
    assert(completions.status[1] == ESP_VISION_RUN_CANCELLED);

    assert(esp_vision_runtime_close(runtime) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_get_state(runtime) == ESP_VISION_RUNTIME_CLOSED);
    assert(esp_vision_runtime_destroy(runtime) == ESP_VISION_RUN_OK);
}

int main(void)
{
    tracker_reset_and_model_switch();
    stop_waits_and_returns_only_accepted_inputs();
    puts("ESP-VISION Runtime S3 adapter contract: PASS");
    return 0;
}
