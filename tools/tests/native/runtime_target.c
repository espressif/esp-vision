/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "elf_identity.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vision_runtime.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "rom_vfs.h"
#include "vision_models.h"
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) fail(#test, __LINE__); } while (0)
#define OK(operation) CHECK((operation) == ESP_VISION_RUN_OK)
#define DEADLINE_US INT64_C(5000000)

enum { ACTIVE, QUEUED, REJECTED, DISPLACED, LATEST, FRESH, CANCEL_ONLY, PROBE_COUNT };

typedef struct {
    esp_vision_runtime_t *runtime;
    atomic_bool entered, resume;
    atomic_uint calls, reentry_rejected;
    atomic_int stopped;
} test_runtime_t;

typedef struct {
    test_runtime_t *test;
    atomic_uint returned;
    uint8_t pixels[4];
    bool reenter, completed;
    esp_vision_request_id_t id;
    esp_vision_run_status_t status;
    uint32_t epoch;
} test_input_t;

static void fail(const char *test, unsigned line)
{
    printf("FAIL native_runtime_target line=%u check=%s\n", line, test);
    fflush(stdout);
    abort();
}

static void wait_true(const atomic_bool *flag)
{
    int64_t deadline = esp_timer_get_time() + DEADLINE_US;
    while (!atomic_load(flag)) {
        CHECK(esp_timer_get_time() < deadline);
        vTaskDelay(1);
    }
}

static esp_vision_run_status_t blocked_load(const void *config, size_t size, void **instance)
{
    CHECK(size == sizeof(test_runtime_t *));
    memcpy(instance, config, size);
    return ESP_VISION_RUN_OK;
}

static esp_vision_run_status_t blocked_unload(void **instance)
{
    *instance = NULL;
    return ESP_VISION_RUN_OK;
}

static esp_vision_model_contract_t blocked_contract(void *instance)
{
    (void)instance;
    return (esp_vision_model_contract_t) {
        .input_kinds = 1u << ESP_VISION_INPUT_GRAY8, .result_kind = ESP_VISION_RESULT_TENSORS
    };
}

static esp_vision_run_status_t blocked_run(void *instance, void *state,
                                           const esp_vision_input_t *input,
                                           const esp_vision_region_t *region,
                                           const esp_vision_model_parameters_t *parameters,
                                           esp_vision_output_t *output)
{
    (void)state;
    (void)input;
    (void)region;
    (void)parameters;
    (void)output;
    test_runtime_t *test = instance;
    atomic_fetch_add(&test->calls, 1);
    atomic_store(&test->entered, true);
    wait_true(&test->resume);
    return ESP_VISION_RUN_OK;
}

static const esp_vision_model_operations_t blocked_model = {
    .load = blocked_load, .unload = blocked_unload, .contract = blocked_contract, .run = blocked_run
};

static void release_image(void *context)
{
    test_input_t *input = context;
    CHECK(atomic_fetch_add(&input->returned, 1) == 0);
    if (input->reenter) {
        CHECK(esp_vision_runtime_stop(input->test->runtime) == ESP_VISION_RUN_BUSY);
        atomic_fetch_add(&input->test->reentry_rejected, 1);
    }
}

static esp_vision_input_t image_view(test_input_t *input)
{
    return (esp_vision_input_t) {
        .data = input->pixels, .bytes = sizeof(input->pixels), .kind = ESP_VISION_INPUT_GRAY8,
        .width = 2, .height = 2, .stride = 2, .source_epoch = input->epoch,
        .release = release_image, .release_context = input
    };
}

static void record_job(const esp_vision_runtime_completion_t *done, void *context)
{
    test_input_t *inputs = context;
    CHECK(done->origin == ESP_VISION_COMPLETION_SUBMIT);
    CHECK(done->cookie == &inputs[ACTIVE] || done->cookie == &inputs[QUEUED] ||
          done->cookie == &inputs[FRESH] || done->cookie == &inputs[CANCEL_ONLY]);
    test_input_t *input = done->cookie;
    CHECK(done->id == input->id && done->source_epoch == input->epoch);
    CHECK(done->status == input->status && !input->completed && atomic_load(&input->returned) == 1);
    input->completed = true;
}

static void wait_job(esp_vision_runtime_t *runtime, test_input_t *inputs, size_t index)
{
    const int64_t deadline = esp_timer_get_time() + DEADLINE_US;
    while (!inputs[index].completed) {
        CHECK(esp_timer_get_time() < deadline);
        esp_vision_runtime_dispatch(runtime, record_job, inputs);
        vTaskDelay(1);
    }
}

static void stop_runtime(void *arg)
{
    test_runtime_t *test = arg;
    atomic_store(&test->stopped, esp_vision_runtime_stop(test->runtime));
    vTaskSuspend(NULL);
}

static void wait_task_state(TaskHandle_t task, eTaskState state)
{
    const int64_t deadline = esp_timer_get_time() + DEADLINE_US;
    while (eTaskGetState(task) != state) {
        CHECK(esp_timer_get_time() < deadline);
        vTaskDelay(1);
    }
}

static esp_vision_runtime_plan_t single_stage(uint32_t model)
{
    return (esp_vision_runtime_plan_t) {
        .stage_count = 1, .stages = {{.model = model, .input_stage = -1, .max_targets = 1, .output_bytes = 128}}
    };
}

static esp_vision_runtime_t *make_runtime(void)
{
    const esp_vision_runtime_config_t config = {
        .queue_depth = 1, .completion_count = 4, .max_calls = 1, .result_bytes = 128
    };
    esp_vision_runtime_t *runtime = esp_vision_runtime_create(&config);
    CHECK(runtime && esp_vision_runtime_get_state(runtime) == ESP_VISION_RUNTIME_IDLE);
    return runtime;
}

static void queue_lifecycle(unsigned round)
{
    const size_t free_before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    test_runtime_t test = {.runtime = make_runtime()};
    test_runtime_t *config = &test;
    uint32_t id;
    OK(esp_vision_runtime_register_model(test.runtime, &blocked_model, &config, sizeof(config), &id));
    OK(esp_vision_runtime_load_model(test.runtime, id));
    const esp_vision_runtime_plan_t plan = single_stage(id);
    const esp_vision_runtime_source_t source = {0};
    esp_vision_runtime_binding_t binding;
    OK(esp_vision_runtime_start(test.runtime, &source, &plan, &binding));

    test_input_t inputs[PROBE_COUNT] = {0};
    for (size_t i = 0; i < PROBE_COUNT; ++i) {
        inputs[i].test = &test;
        inputs[i].epoch = binding.epoch;
    }
    // Exercise cancel() before scheduling any STOP. STOP also cancels
    // active and queued work, so its result cannot prove this request.
    inputs[CANCEL_ONLY].status = ESP_VISION_RUN_CANCELLED;
    esp_vision_input_t cancel_only = image_view(&inputs[CANCEL_ONLY]);
    OK(esp_vision_runtime_submit(test.runtime, &cancel_only, &inputs[CANCEL_ONLY], &inputs[CANCEL_ONLY].id));
    wait_true(&test.entered);
    OK(esp_vision_runtime_cancel(test.runtime, inputs[CANCEL_ONLY].id));
    atomic_store(&test.resume, true);
    wait_job(test.runtime, inputs, CANCEL_ONLY);
    CHECK(esp_vision_runtime_get_state(test.runtime) == ESP_VISION_RUNTIME_RUNNING);
    CHECK(atomic_load(&test.calls) == 1);
    atomic_store(&test.entered, false);
    atomic_store(&test.resume, false);

    inputs[DISPLACED].reenter = true;
    inputs[ACTIVE].status = inputs[QUEUED].status = ESP_VISION_RUN_CANCELLED;
    esp_vision_input_t active = image_view(&inputs[ACTIVE]);
    OK(esp_vision_runtime_submit(test.runtime, &active, &inputs[ACTIVE], &inputs[ACTIVE].id));
    wait_true(&test.entered);
    esp_vision_input_t queued = image_view(&inputs[QUEUED]);
    OK(esp_vision_runtime_submit(test.runtime, &queued, &inputs[QUEUED], &inputs[QUEUED].id));
    esp_vision_input_t rejected = image_view(&inputs[REJECTED]);
    CHECK(esp_vision_runtime_submit(test.runtime, &rejected, NULL, &inputs[REJECTED].id) == ESP_VISION_RUN_BUSY);
    CHECK(inputs[REJECTED].id == 0 && atomic_load(&inputs[REJECTED].returned) == 0);
    esp_vision_input_t displaced = image_view(&inputs[DISPLACED]);
    esp_vision_input_t latest = image_view(&inputs[LATEST]);
    OK(esp_vision_runtime_offer(test.runtime, binding.epoch, &displaced));
    OK(esp_vision_runtime_offer(test.runtime, binding.epoch, &latest));
    CHECK(atomic_load(&inputs[DISPLACED].returned) == 1 && atomic_load(&test.reentry_rejected) == 1);

    TaskHandle_t stopper;
    const int64_t stop_start = esp_timer_get_time();
    CHECK(xTaskCreate(stop_runtime, "runtime_target_stop", 3072, &test, tskIDLE_PRIORITY + 1, &stopper) == pdPASS);
    // The stop command is the only management request in flight, so the
    // stopper blocks only after enqueueing STOP while the model still runs.
    wait_task_state(stopper, eBlocked);
    CHECK(atomic_load(&inputs[ACTIVE].returned) == 0);
    atomic_store(&test.resume, true);
    wait_task_state(stopper, eSuspended);
    const int64_t stop_us = esp_timer_get_time() - stop_start;
    CHECK(atomic_load(&test.stopped) == ESP_VISION_RUN_OK);
    vTaskDelete(stopper);
    CHECK(esp_vision_runtime_get_state(test.runtime) == ESP_VISION_RUNTIME_IDLE);
    for (size_t i = ACTIVE; i <= LATEST; ++i) {
        CHECK(atomic_load(&inputs[i].returned) == (i == REJECTED ? 0 : 1));
    }
    while (esp_vision_runtime_dispatch(test.runtime, record_job, inputs)) {}
    CHECK(inputs[ACTIVE].completed && inputs[QUEUED].completed);

    const uint32_t old_epoch = binding.epoch;
    OK(esp_vision_runtime_start(test.runtime, &source, &plan, &binding));
    CHECK(binding.epoch != old_epoch);
    CHECK(esp_vision_runtime_offer(test.runtime, old_epoch, &rejected) == ESP_VISION_RUN_NOT_READY);
    inputs[FRESH].epoch = binding.epoch;
    esp_vision_input_t fresh = image_view(&inputs[FRESH]);
    OK(esp_vision_runtime_submit(test.runtime, &fresh, &inputs[FRESH], &inputs[FRESH].id));
    wait_job(test.runtime, inputs, FRESH);
    CHECK(atomic_load(&test.calls) == 3);
    CHECK(atomic_load(&inputs[FRESH].returned) == 1 && atomic_load(&inputs[REJECTED].returned) == 0);
    OK(esp_vision_runtime_stop(test.runtime));
    OK(esp_vision_runtime_close(test.runtime));
    CHECK(!esp_vision_runtime_dispatch(test.runtime, record_job, inputs));
    OK(esp_vision_runtime_destroy(test.runtime));
    printf("RUNTIME_QUEUE_PASS round=%u accepted=6 released=6 cancel_request=1 stop_cancelled=2 reentry=1 stop_us=%" PRId64
           " heap_before=%zu heap_after=%zu\n", round, stop_us, free_before, heap_caps_get_free_size(MALLOC_CAP_8BIT));
}

typedef struct {
    atomic_uint returned;
    esp_vision_request_id_t id;
    int8_t expected;
    bool completed;
} sine_case_t;

static void release_tensor(void *context)
{
    sine_case_t *test = context;
    CHECK(atomic_fetch_add(&test->returned, 1) == 0);
}

static void check_sine(const esp_vision_runtime_completion_t *done, void *context)
{
    sine_case_t *test = context;
    CHECK(done->origin == ESP_VISION_COMPLETION_SUBMIT && done->id == test->id && done->cookie == test);
    CHECK(!test->completed && atomic_load(&test->returned) == 1);
    CHECK(done->status == ESP_VISION_RUN_OK && done->call_count == 1 && done->completed_stages == 1);
    CHECK(done->calls[0].status == ESP_VISION_RUN_OK);
    const esp_vision_output_t *output = &done->calls[0].output;
    CHECK(output->kind == ESP_VISION_RESULT_TENSORS && output->count == 1 && !output->truncated);
    CHECK(output->bytes >= sizeof(esp_vision_tensor_view_t));
    esp_vision_tensor_view_t tensor;
    memcpy(&tensor, output->data, sizeof(tensor));
    CHECK(tensor.bytes == 1 && tensor.offset >= sizeof(tensor) && tensor.offset < output->bytes);
    CHECK(tensor.dtype == 'b' && tensor.rank == 2 && tensor.shape[0] == 1 && tensor.shape[1] == 1);
    CHECK(tensor.zero_point == 4 && tensor.scale == 0.008472034707665443f);
    CHECK(((const int8_t *)output->data)[tensor.offset] == test->expected);
    test->completed = true;
}

static void sine_lifecycle(unsigned round, int8_t raw, int8_t expected)
{
    esp_vision_runtime_t *runtime = make_runtime();
    esp_vision_model_config_t config;
    esp_vision_model_config_init(&config, ESP_VISION_MODEL_TFLITE);
    snprintf(config.paths[0], sizeof(config.paths[0]), "/models/sine.tflite");
    uint32_t model;
    OK(esp_vision_runtime_register_model(runtime, esp_vision_model_operations(), &config, sizeof(config), &model));
    OK(esp_vision_runtime_load_model(runtime, model));
    const esp_vision_runtime_plan_t plan = single_stage(model);
    const esp_vision_runtime_source_t source = {0};
    esp_vision_runtime_binding_t binding;
    OK(esp_vision_runtime_start(runtime, &source, &plan, &binding));
    const esp_vision_tensor_view_t tensor = {
        .offset = 0, .bytes = 1, .shape = {1, 1}, .rank = 2, .dtype = 'b',
        .scale = 0.024573976173996925f, .zero_point = -128
    };
    sine_case_t test = {.expected = expected};
    const esp_vision_input_t input = {
        .data = &raw, .bytes = 1, .kind = ESP_VISION_INPUT_TENSORS,
        .tensors = &tensor, .tensor_count = 1, .release = release_tensor, .release_context = &test
    };
    OK(esp_vision_runtime_submit(runtime, &input, &test, &test.id));
    const int64_t deadline = esp_timer_get_time() + DEADLINE_US;
    while (!test.completed) {
        CHECK(esp_timer_get_time() < deadline);
        esp_vision_runtime_dispatch(runtime, check_sine, &test);
        vTaskDelay(1);
    }
    OK(esp_vision_runtime_stop(runtime));
    OK(esp_vision_runtime_unregister_model(runtime, model));
    OK(esp_vision_runtime_close(runtime));
    CHECK(esp_vision_runtime_get_state(runtime) == ESP_VISION_RUNTIME_CLOSED);
    OK(esp_vision_runtime_destroy(runtime));
    CHECK(atomic_load(&test.returned) == 1);
    printf("RUNTIME_SINE_PASS round=%u input=%d output=%d accepted=1 released=1\n", round, raw, expected);
}

void app_main(void)
{
    char elf_sha256[65];
    native_elf_sha256(elf_sha256);
    printf("NATIVE_RUNTIME_TARGET_BEGIN elf_sha256=%s\n", elf_sha256);
    for (unsigned i = 1; i <= 10; ++i) {
        queue_lifecycle(i);
    }
    CHECK(native_rom_vfs_register() == ESP_OK);
    /* Integer reference, tools/tests/vision_libs_s2/sine_oracle.py. */
    sine_lifecycle(1, -128, 4);
    sine_lifecycle(2, -64, 127);
    sine_lifecycle(3, 64, -128);
    CHECK(native_rom_vfs_unregister() == ESP_OK);
    puts("NATIVE_RUNTIME_TARGET_DONE status=PASS queue_rounds=10 sine_rounds=3");
}
