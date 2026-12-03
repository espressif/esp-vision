/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#define _POSIX_C_SOURCE 200809L
#include "vision_runtime_internal.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    pthread_mutex_t mutex;
    esp_vision_runtime_core_t *runtime;
    int released, calls, initialized, resets, starts, stops, loads, unloads;
    bool quiet, stop_in_run, stop_in_start, fail_init, fail_start;
    bool fail_first_run, fail_load;
    bool fail_unload, fail_reset;
    int corrupt_output;
    esp_vision_stage_result_t last_call;
    esp_vision_result_kind_t result_kind;
    esp_vision_runtime_completion_t events[64];
    size_t event_count;
    uint32_t epoch;
    esp_vision_request_id_t close_id;
} fixture_t;

static void lock(void *ctx)
{
    assert(!pthread_mutex_lock(&((fixture_t *)ctx)->mutex));
}
static void unlock(void *ctx)
{
    assert(!pthread_mutex_unlock(&((fixture_t *)ctx)->mutex));
}
static void released(void *ctx)
{
    fixture_t *f = ctx;
    assert(!pthread_mutex_trylock(&f->mutex));
    ++f->released;
    assert(!pthread_mutex_unlock(&f->mutex));
}
static esp_vision_run_status_t load(const void *config, size_t size, void **instance)
{
    assert(size == sizeof(fixture_t *));
    fixture_t *f;
    memcpy(&f, config, size);
    *instance = f;
    ++f->loads;
    return f->fail_load ? ESP_VISION_RUN_NO_MEMORY : ESP_VISION_RUN_OK;
}
static esp_vision_run_status_t unload(void **instance)
{
    ++((fixture_t *)*instance)->unloads;
    if (((fixture_t *) * instance)->fail_unload) {
        return ESP_VISION_RUN_FAILED;
    }
    *instance = NULL;
    return ESP_VISION_RUN_OK;
}
static size_t state_size(void *instance)
{
    (void)instance;
    return sizeof(int);
}
static esp_vision_run_status_t initialize(void *instance, void *state,
                                          const esp_vision_input_t *input, const esp_vision_region_t *seed)
{
    fixture_t *f = instance;
    assert(input->data && seed->width > 0);
    ++f->initialized;
    *(int *)state = 10;
    return f->fail_init ? ESP_VISION_RUN_FAILED : ESP_VISION_RUN_OK;
}
static esp_vision_run_status_t reset(void *instance, void *state)
{
    fixture_t *f = instance;
    ++f->resets;
    if (f->fail_reset) {
        return ESP_VISION_RUN_FAILED;
    }
    *(int *)state = 0;
    return ESP_VISION_RUN_OK;
}
static esp_vision_run_status_t run(void *instance, void *state,
                                   const esp_vision_input_t *input, const esp_vision_region_t *region,
                                   const esp_vision_model_parameters_t *params, esp_vision_output_t *output)
{
    fixture_t *f = instance;
    (void)params;
    assert(input->data && region->width > 0);
    ++f->calls;
    if (f->fail_first_run && f->calls == 1) {
        return ESP_VISION_RUN_FAILED;
    }
    if (state) {
        ++*(int *)state;
    }
    assert(output->capacity >= 2 * sizeof(esp_vision_detection_t));
    esp_vision_detection_t detections[2] = {
        {{0, 0, .25f, .5f}, .9f, 1}, {{.5f, .5f, .25f, .5f}, .8f, 2},
    };
    memcpy(output->data, detections, sizeof(detections));
    output->bytes = sizeof(detections);
    output->count = 2;
    output->kind = ESP_VISION_RESULT_DETECTIONS;
    switch (f->corrupt_output) {
    case 1: output->data = (uint8_t *)input->data; break;
    case 2: output->capacity = SIZE_MAX; output->bytes = SIZE_MAX; break;
    case 3: ++output->count; break;
    case 4: output->kind = ESP_VISION_RESULT_TENSORS; break;
    case 5: {
        esp_vision_tensor_view_t tensor = {.offset = 1000, .bytes = 4, .rank = 1, .shape = {1}, .dtype = 'i'};
        memcpy(output->data, &tensor, sizeof(tensor));
        output->kind = ESP_VISION_RESULT_TENSORS;
        output->bytes = sizeof(tensor) + 4;
        output->count = 1;
        break;
    }
    }
    if (f->stop_in_run) {
        assert(esp_vision_runtime_core_stop(f->runtime, &f->close_id) == ESP_VISION_RUN_OK);
    }
    return ESP_VISION_RUN_OK;
}
static esp_vision_run_status_t start(void *context, uint32_t epoch)
{
    fixture_t *f = context;
    ++f->starts;
    f->epoch = epoch;
    if (f->stop_in_start) {
        assert(esp_vision_runtime_core_get_phase(f->runtime) == ESP_VISION_PHASE_STARTING);
        assert(esp_vision_runtime_core_stop(f->runtime, &f->close_id) == ESP_VISION_RUN_BUSY);
        assert(esp_vision_runtime_core_close(f->runtime, &f->close_id) == ESP_VISION_RUN_BUSY);
    }
    return f->fail_start ? ESP_VISION_RUN_FAILED : ESP_VISION_RUN_OK;
}

static void stop(void *context)
{
    ++((fixture_t *)context)->stops;
}
static bool quiescent(void *context)
{
    return ((fixture_t *)context)->quiet;
}
static void event(const esp_vision_runtime_completion_t *completion, void *context)
{
    fixture_t *f = context;
    assert(!pthread_mutex_trylock(&f->mutex));
    assert(!pthread_mutex_unlock(&f->mutex));
    assert(f->event_count < 64);
    f->events[f->event_count++] = *completion;
    // Reentrant dispatch cannot invalidate the result being borrowed here.
    assert(!esp_vision_runtime_core_dispatch(f->runtime, event, f));
    if (completion->call_count) {
        f->last_call = completion->calls[0];
        assert(completion->calls[0].status != ESP_VISION_RUN_OK || completion->calls[0].output.bytes > 0);
    }
}
static void steps(fixture_t *f)
{
    unsigned i = 0;
    while (esp_vision_runtime_core_step(f->runtime)) {
        assert(++i < 1000);
    }
}
static void events(fixture_t *f)
{
    while (esp_vision_runtime_core_dispatch(f->runtime, event, f)) {}
    esp_vision_runtime_completion_t control;
    if (esp_vision_runtime_core_take_control(f->runtime, &control)) {
        event(&control, f);
    }
}
static void setup(fixture_t *f)
{
    memset(f, 0, sizeof(*f));
    assert(!pthread_mutex_init(&f->mutex, NULL));
    f->quiet = true;
    esp_vision_runtime_core_config_t config = {.queue_depth = 3, .completion_count = 4,
                                               .max_calls = 8, .result_bytes = 1024, .state_bytes = 64, .lock = lock, .unlock = unlock, .context = f
                                              };
    f->runtime = esp_vision_runtime_core_create(&config);
    assert(f->runtime);
}
static esp_vision_model_contract_t contract(void *instance)
{
    fixture_t *f = instance;
    return (esp_vision_model_contract_t) {
        .input_kinds = (1u << ESP_VISION_INPUT_RGB565) | (1u << ESP_VISION_INPUT_GRAY8),
        .result_kind = f->result_kind
    };
}
static uint32_t register_model(fixture_t *f, bool stateful)
{
    esp_vision_model_operations_t ops = {.load = load, .unload = unload, .run = run, .contract = contract};
    if (stateful) {
        ops.state_size = state_size;
        ops.initialize = initialize;
        ops.reset = reset;
    }
    uint32_t id;
    assert(esp_vision_runtime_core_register_model(f->runtime, &ops, &f, sizeof(f), &id) == ESP_VISION_RUN_OK);
    return id;
}
static uint32_t model(fixture_t *f, bool stateful)
{
    uint32_t id = register_model(f, stateful);
    assert(esp_vision_runtime_core_load_model(f->runtime, id) == ESP_VISION_RUN_OK);
    return id;
}
static esp_vision_runtime_plan_t plan(uint32_t id)
{
    esp_vision_runtime_plan_t p = {.stage_count = 1};
    p.stages[0] = (esp_vision_runtime_stage_t) {
        .model = id, .input_stage = -1,
        .max_targets = 1, .output_bytes = 64
    };
    return p;
}
static esp_vision_input_t input(fixture_t *f)
{
    static const uint8_t image[16] = {0};
    return (esp_vision_input_t) {
        .data = image, .bytes = sizeof(image), .kind = ESP_VISION_INPUT_GRAY8,
        .width = 4, .height = 4, .stride = 4, .release = released, .release_context = f
    };
}
static void bind_source(fixture_t *f, const esp_vision_runtime_plan_t *p)
{
    esp_vision_runtime_source_t source = {.start = start, .stop = stop, .quiescent = quiescent, .context = f};
    esp_vision_request_id_t id;
    assert(esp_vision_runtime_core_bind(f->runtime, &source, p, &id) == ESP_VISION_RUN_OK);
    steps(f);
    events(f);
    assert(f->events[f->event_count - 1].status == ESP_VISION_RUN_OK);
}
static void stop_runtime(fixture_t *f)
{
    esp_vision_request_id_t id;
    assert(esp_vision_runtime_core_stop(f->runtime, &id) == ESP_VISION_RUN_OK);
    steps(f);
    events(f);
    assert(esp_vision_runtime_core_get_phase(f->runtime) == ESP_VISION_PHASE_IDLE);
}
static void teardown(fixture_t *f)
{
    f->quiet = true;
    steps(f);
    events(f);
    if (esp_vision_runtime_core_get_phase(f->runtime) == ESP_VISION_PHASE_RUNNING) {
        stop_runtime(f);
    }
    if (esp_vision_runtime_core_get_phase(f->runtime) == ESP_VISION_PHASE_IDLE) {
        esp_vision_request_id_t id;
        assert(esp_vision_runtime_core_close(f->runtime, &id) == ESP_VISION_RUN_OK);
        steps(f);
        events(f);
    }
    assert(esp_vision_runtime_core_destroy(f->runtime) == ESP_VISION_RUN_OK);
    assert(!pthread_mutex_destroy(&f->mutex));
}

static void test_cascade_and_backpressure(void)
{
    fixture_t f;
    setup(&f);
    uint32_t id = model(&f, false);
    esp_vision_runtime_plan_t p = plan(id);
    p.stage_count = 2;
    p.stages[1] = p.stages[0];
    p.stages[1].input_stage = 0;
    p.stages[1].max_targets = 2;
    bind_source(&f, &p);
    f.event_count = 0;
    esp_vision_input_t image = input(&f);
    esp_vision_request_id_t requests[5];
    for (size_t i = 0; i < 4; ++i) {
        assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &requests[i]) == ESP_VISION_RUN_OK);
        assert(esp_vision_runtime_core_unload_model(f.runtime, id) == ESP_VISION_RUN_BUSY);
        steps(&f);
    }
    assert(f.calls == 12 && f.released == 4);
    assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &requests[4]) == ESP_VISION_RUN_BUSY);
    // Model changes are rejected until the active plan is stopped.
    assert(esp_vision_runtime_core_unload_model(f.runtime, id) == ESP_VISION_RUN_BUSY);
    stop_runtime(&f);
    assert(esp_vision_runtime_core_unload_model(f.runtime, id) == ESP_VISION_RUN_OK);
    esp_vision_request_id_t close;
    assert(esp_vision_runtime_core_close(f.runtime, &close) == ESP_VISION_RUN_OK);
    steps(&f);
    assert(esp_vision_runtime_core_destroy(f.runtime) == ESP_VISION_RUN_BUSY);
    events(&f);
    assert(f.event_count == 6 && f.events[5].id == close);
    for (size_t i = 0; i < 4; ++i) {
        assert(f.events[i].id == requests[i] && f.events[i].call_count == 3);
    }
    teardown(&f);
}

static void test_serial_switch(void)
{
    fixture_t f;
    setup(&f);
    esp_vision_runtime_plan_t p = plan(model(&f, false));
    bind_source(&f, &p);
    uint32_t old_epoch = f.epoch;
    esp_vision_input_t image = input(&f);
    image.source_epoch = old_epoch;
    assert(esp_vision_runtime_core_offer(f.runtime, old_epoch, &image) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_core_offer(f.runtime, old_epoch, &image) == ESP_VISION_RUN_OK);
    assert(f.released == 1);
    esp_vision_request_id_t job, bind = 123, stopped, closed = 456;
    assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &job) == ESP_VISION_RUN_OK);
    esp_vision_runtime_source_t source = {.start = start, .stop = stop, .quiescent = quiescent, .context = &f};
    assert(esp_vision_runtime_core_bind(f.runtime, &source, &p, &bind) == ESP_VISION_RUN_BUSY);
    assert(esp_vision_runtime_core_close(f.runtime, &closed) == ESP_VISION_RUN_BUSY);
    assert(bind == 123 && closed == 456);
    assert(esp_vision_runtime_core_stop(f.runtime, &stopped) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_core_get_phase(f.runtime) == ESP_VISION_PHASE_STOPPING);
    assert(esp_vision_runtime_core_bind(f.runtime, &source, &p, &bind) == ESP_VISION_RUN_BUSY);
    assert(esp_vision_runtime_core_close(f.runtime, &closed) == ESP_VISION_RUN_BUSY);
    assert(esp_vision_runtime_core_stop(f.runtime, &closed) == ESP_VISION_RUN_BUSY);
    assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &closed) == ESP_VISION_RUN_BUSY);
    assert(esp_vision_runtime_core_offer(f.runtime, old_epoch, &image) == ESP_VISION_RUN_NOT_READY);
    f.quiet = false;
    steps(&f);
    events(&f);
    assert(f.calls == 0 && f.released == 3 && f.starts == 1 && f.stops == 1);
    assert(f.event_count == 2 && f.events[1].id == job && f.events[1].status == ESP_VISION_RUN_CANCELLED);
    assert(esp_vision_runtime_core_get_phase(f.runtime) == ESP_VISION_PHASE_STOPPING);
    f.quiet = true;
    steps(&f);
    assert(esp_vision_runtime_core_get_phase(f.runtime) == ESP_VISION_PHASE_IDLE);
    // The single control slot is retained until its completion is dispatched.
    assert(esp_vision_runtime_core_bind(f.runtime, &source, &p, &bind) == ESP_VISION_RUN_BUSY);
    events(&f);
    assert(f.event_count == 3 && f.events[2].id == stopped);
    bind_source(&f, &p);
    assert(f.epoch != old_epoch && f.starts == 2);
    assert(esp_vision_runtime_core_offer(f.runtime, old_epoch, &image) == ESP_VISION_RUN_NOT_READY);
    teardown(&f);
}

static void test_stop_during_operation(void)
{
    fixture_t f;
    setup(&f);
    esp_vision_runtime_plan_t p = plan(model(&f, true));
    p.stage_count = 2;
    p.stages[1] = plan(model(&f, false)).stages[0];
    bind_source(&f, &p);
    assert(f.events[0].needs_init == 1);
    esp_vision_region_t roi = {.width = .5f, .height = .5f};
    assert(esp_vision_runtime_core_seed(f.runtime, f.epoch, 0, &roi) == ESP_VISION_RUN_OK);
    esp_vision_input_t image = input(&f);
    f.stop_in_run = true;
    assert(esp_vision_runtime_core_offer(f.runtime, f.epoch, &image) == ESP_VISION_RUN_OK);
    steps(&f);
    events(&f);
    assert(f.initialized == 1 && f.calls == 1 && f.released == 1);
    assert(f.events[1].status == ESP_VISION_RUN_CANCELLED && f.events[2].id == f.close_id);
    teardown(&f);
}

static void test_seed_failure_not_retried(void)
{
    fixture_t f;
    setup(&f);
    esp_vision_runtime_plan_t p = plan(model(&f, true));
    bind_source(&f, &p);
    esp_vision_region_t roi = {.width = .5f, .height = .5f};
    assert(esp_vision_runtime_core_seed(f.runtime, f.epoch, 0, &roi) == ESP_VISION_RUN_OK);
    f.fail_init = true;
    esp_vision_input_t image = input(&f);
    for (int i = 0; i < 3; ++i) {
        assert(esp_vision_runtime_core_offer(f.runtime, f.epoch, &image) == ESP_VISION_RUN_OK);
        steps(&f);
        events(&f);
    }
    assert(f.initialized == 1 && f.calls == 0 && f.released == 3);
    assert(f.events[3].unready_stages == 1);
    teardown(&f);
}

static void test_start_serialization_and_failure(void)
{
    for (int fail_start = 0; fail_start < 2; ++fail_start) {
        fixture_t f;
        setup(&f);
        esp_vision_runtime_plan_t p = plan(model(&f, false));
        f.stop_in_start = true;
        f.fail_start = fail_start;
        f.quiet = false;
        esp_vision_runtime_source_t source = {.start = start, .stop = stop, .quiescent = quiescent, .context = &f};
        esp_vision_request_id_t bind, other = 99;
        assert(esp_vision_runtime_core_bind(f.runtime, &source, &p, &bind) == ESP_VISION_RUN_OK);
        assert(esp_vision_runtime_core_get_phase(f.runtime) == ESP_VISION_PHASE_STARTING);
        assert(esp_vision_runtime_core_bind(f.runtime, &source, &p, &other) == ESP_VISION_RUN_BUSY);
        steps(&f);
        events(&f);
        assert(f.starts == 1);
        if (fail_start) {
            assert(f.stops == 1 && f.event_count == 0);
            assert(esp_vision_runtime_core_get_phase(f.runtime) == ESP_VISION_PHASE_STOPPING);
            f.quiet = true;
            steps(&f);
            events(&f);
            assert(f.events[0].id == bind && f.events[0].status == ESP_VISION_RUN_FAILED);
            assert(esp_vision_runtime_core_get_phase(f.runtime) == ESP_VISION_PHASE_IDLE);
        } else {
            assert(f.events[0].id == bind && f.events[0].status == ESP_VISION_RUN_OK);
            assert(esp_vision_runtime_core_get_phase(f.runtime) == ESP_VISION_PHASE_RUNNING);
        }
        teardown(&f);
    }
}

typedef struct {
    fixture_t *fixture;
    pthread_barrier_t entered, resume;
} return_race_t;
static void delayed_return(void *context)
{
    return_race_t *race = context;
    pthread_barrier_wait(&race->entered);
    pthread_barrier_wait(&race->resume);
    released(race->fixture);
}
static void *replace_latest(void *context)
{
    fixture_t *f = context;
    esp_vision_input_t image = input(f);
    assert(esp_vision_runtime_core_offer(f->runtime, f->epoch, &image) == ESP_VISION_RUN_OK);
    return NULL;
}
static void test_stop_waits_for_concurrent_return(void)
{
    fixture_t f;
    setup(&f);
    esp_vision_runtime_plan_t p = plan(model(&f, false));
    bind_source(&f, &p);
    return_race_t race = {.fixture = &f};
    assert(!pthread_barrier_init(&race.entered, NULL, 2));
    assert(!pthread_barrier_init(&race.resume, NULL, 2));
    esp_vision_input_t image = input(&f);
    image.release = delayed_return;
    image.release_context = &race;
    assert(esp_vision_runtime_core_offer(f.runtime, f.epoch, &image) == ESP_VISION_RUN_OK);
    pthread_t producer;
    assert(!pthread_create(&producer, NULL, replace_latest, &f));
    pthread_barrier_wait(&race.entered);
    esp_vision_request_id_t closed;
    assert(esp_vision_runtime_core_stop(f.runtime, &closed) == ESP_VISION_RUN_OK);
    steps(&f);
    events(&f);
    // Driver reports quiet, but the displaced frame's owner is still using
    // its return context on another task. STOP must not be published yet.
    assert(f.event_count == 1 && f.released == 1);
    pthread_barrier_wait(&race.resume);
    assert(!pthread_join(producer, NULL));
    steps(&f);
    events(&f);
    assert(f.event_count == 2 && f.events[1].id == closed && f.released == 2);
    assert(!pthread_barrier_destroy(&race.entered));
    assert(!pthread_barrier_destroy(&race.resume));
    teardown(&f);
}

static void test_stop_cancels_job_tail(void)
{
    fixture_t f;
    setup(&f);
    esp_vision_runtime_plan_t p = plan(model(&f, false));
    p.stage_count = 2;
    p.stages[1] = p.stages[0];
    bind_source(&f, &p);
    esp_vision_input_t image = input(&f);
    esp_vision_request_id_t job, stopped;
    assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &job) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_core_step(f.runtime));
    assert(esp_vision_runtime_core_step(f.runtime));
    assert(f.calls == 1);
    assert(esp_vision_runtime_core_stop(f.runtime, &stopped) == ESP_VISION_RUN_OK);
    steps(&f);
    events(&f);
    assert(f.events[1].id == job && f.events[1].status == ESP_VISION_RUN_CANCELLED);
    assert(f.events[2].id == stopped && f.calls == 1 && f.released == 1);
    teardown(&f);
}

static void test_idle_and_closed_admission(void)
{
    fixture_t f;
    setup(&f);
    esp_vision_runtime_plan_t p = plan(model(&f, false));
    esp_vision_input_t image = input(&f);
    esp_vision_request_id_t id = 42, close;
    esp_vision_runtime_source_t source = {0};
    assert(esp_vision_runtime_core_get_phase(f.runtime) == ESP_VISION_PHASE_IDLE);
    assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &id) == ESP_VISION_RUN_BUSY);
    assert(esp_vision_runtime_core_close(f.runtime, &close) == ESP_VISION_RUN_OK);
    for (int pass = 0; pass < 2; ++pass) {
        assert(esp_vision_runtime_core_get_phase(f.runtime) == (pass ? ESP_VISION_PHASE_CLOSED : ESP_VISION_PHASE_CLOSING));
        assert(esp_vision_runtime_core_bind(f.runtime, &source, &p, &id) == ESP_VISION_RUN_BUSY);
        assert(esp_vision_runtime_core_close(f.runtime, &id) == ESP_VISION_RUN_BUSY);
        assert(esp_vision_runtime_core_stop(f.runtime, &id) == ESP_VISION_RUN_BUSY);
        assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &id) == ESP_VISION_RUN_BUSY);
        assert(esp_vision_runtime_core_offer(f.runtime, 0, &image) == ESP_VISION_RUN_NOT_READY);
        assert(esp_vision_runtime_core_load_model(f.runtime, p.stages[0].model) == ESP_VISION_RUN_BUSY);
        assert(esp_vision_runtime_core_unload_model(f.runtime, p.stages[0].model) == ESP_VISION_RUN_BUSY);
        assert(esp_vision_runtime_core_destroy(f.runtime) == ESP_VISION_RUN_BUSY);
        steps(&f);
    }
    assert(id == 42 && f.released == 0);
    events(&f);
    assert(f.event_count == 1 && f.events[0].id == close);
    teardown(&f);
}

static int allocation_limit, allocation_count, allocation_live;
static void *limited_allocate(size_t bytes, void *context)
{
    (void)context;
    if (allocation_count++ == allocation_limit) {
        return NULL;
    }
    void *pointer = malloc(bytes);
    if (pointer) {
        ++allocation_live;
    }
    return pointer;
}
static void limited_free(void *pointer, void *context)
{
    (void)context;
    if (pointer) {
        --allocation_live;
        free(pointer);
    }
}
static void test_partial_allocation_cleanup(void)
{
    for (int limit = 0; limit < 20; ++limit) {
        fixture_t f = {0};
        assert(!pthread_mutex_init(&f.mutex, NULL));
        allocation_limit = limit;
        allocation_count = allocation_live = 0;
        esp_vision_runtime_core_config_t config = {.queue_depth = 2, .completion_count = 4,
                                                   .max_calls = 8, .result_bytes = 4096, .state_bytes = 1024,
                                                   .lock = lock, .unlock = unlock, .context = &f,
                                                   .allocate = limited_allocate, .deallocate = limited_free
                                                  };
        f.runtime = esp_vision_runtime_core_create(&config);
        if (f.runtime) {
            teardown(&f);
        } else {
            assert(!pthread_mutex_destroy(&f.mutex));
        }
        assert(!allocation_live);
    }
}

static void test_plan_contract_rejection(void)
{
    fixture_t f;
    setup(&f);
    f.result_kind = ESP_VISION_RESULT_CLASSIFICATION;
    esp_vision_runtime_plan_t p = plan(model(&f, false));
    p.stage_count = 2;
    p.stages[1] = p.stages[0];
    p.stages[1].input_stage = 0;
    esp_vision_input_t image = input(&f);
    esp_vision_request_id_t id = 123;
    esp_vision_runtime_source_t source = {0};
    assert(esp_vision_runtime_core_bind(f.runtime, &source, &p, &id) == ESP_VISION_RUN_UNSUPPORTED);
    assert(id == 123 && f.released == 0 && f.event_count == 0);
    p.stage_count = 1;
    esp_vision_tensor_view_t tensor = {.bytes = 16, .rank = 1, .shape = {16}, .dtype = 'B'};
    image.kind = ESP_VISION_INPUT_TENSORS;
    image.tensors = &tensor;
    image.tensor_count = 1;
    bind_source(&f, &p);
    assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &id) == ESP_VISION_RUN_UNSUPPORTED);
    assert(esp_vision_runtime_core_offer(f.runtime, f.epoch, &image) == ESP_VISION_RUN_UNSUPPORTED);
    assert(f.released == 0);
    teardown(&f);
}
static void test_failure_policy(void)
{
    for (int keep_going = 0; keep_going < 2; ++keep_going) {
        fixture_t f;
        setup(&f);
        f.fail_first_run = true;
        esp_vision_runtime_plan_t p = plan(model(&f, false));
        p.stage_count = 2;
        p.stages[1] = p.stages[0];
        p.stages[0].continue_on_error = keep_going;
        bind_source(&f, &p);
        f.event_count = 0;
        esp_vision_input_t image = input(&f);
        esp_vision_request_id_t id;
        assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &id) == ESP_VISION_RUN_OK);
        steps(&f);
        events(&f);
        assert(f.events[0].status == ESP_VISION_RUN_PARTIAL && f.events[0].failed_stages == 1);
        assert(f.events[0].call_count == (size_t)(keep_going + 1));
        assert(f.events[0].skipped_stages == (keep_going ? 0u : 2u));
        assert(f.calls == keep_going + 1 && f.released == 1);
        teardown(&f);
    }
}
static void test_load_failure_releases_instance_and_allows_retry(void)
{
    fixture_t f;
    setup(&f);
    uint32_t id = register_model(&f, false);
    esp_vision_runtime_plan_t p = plan(id);
    esp_vision_runtime_source_t source = {.start = start, .context = &f};
    esp_vision_request_id_t binding = 123;
    f.fail_load = true;
    assert(esp_vision_runtime_core_load_model(f.runtime, id) == ESP_VISION_RUN_NO_MEMORY);
    assert(f.loads == 1 && f.unloads == 1);
    assert(esp_vision_runtime_core_get_phase(f.runtime) == ESP_VISION_PHASE_IDLE);
    assert(esp_vision_runtime_core_bind(f.runtime, &source, &p, &binding) == ESP_VISION_RUN_NOT_READY);
    assert(binding == 123 && f.starts == 0);
    f.fail_load = false;
    assert(esp_vision_runtime_core_load_model(f.runtime, id) == ESP_VISION_RUN_OK);
    bind_source(&f, &p);
    esp_vision_input_t image = input(&f);
    esp_vision_request_id_t job;
    assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &job) == ESP_VISION_RUN_OK);
    steps(&f);
    events(&f);
    assert(f.event_count == 2 && f.events[1].id == job && f.events[1].status == ESP_VISION_RUN_OK);
    assert(f.released == 1 && f.calls == 1 && f.loads == 2 && f.unloads == 1);
    teardown(&f);
    assert(f.unloads == 2);
}
static void test_initialization_failure_policy(void)
{
    fixture_t f;
    setup(&f);
    f.fail_init = true;
    esp_vision_runtime_plan_t p = plan(model(&f, true));
    p.stage_count = 2;
    p.stages[1] = plan(model(&f, false)).stages[0];
    bind_source(&f, &p);
    f.event_count = 0;
    esp_vision_input_t image = input(&f);
    image.has_seed = true;
    image.seed = (esp_vision_region_t) {
        0, 0, 1, 1
    };
    esp_vision_request_id_t id;
    assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &id) == ESP_VISION_RUN_OK);
    steps(&f);
    events(&f);
    assert(f.initialized == 1 && f.calls == 0 && f.released == 1);
    assert(f.events[0].status == ESP_VISION_RUN_PARTIAL && f.events[0].needs_init == 1);
    assert(f.events[0].failed_stages == 1 && f.events[0].skipped_stages == 2);
    teardown(&f);
}
static void test_failed_cleanup_retains_resources_for_retry(void)
{
    fixture_t f;
    setup(&f);
    uint32_t id = register_model(&f, true);
    f.fail_load = f.fail_unload = true;
    assert(esp_vision_runtime_core_load_model(f.runtime, id) == ESP_VISION_RUN_NO_MEMORY);
    f.fail_load = false;
    assert(esp_vision_runtime_core_load_model(f.runtime, id) == ESP_VISION_RUN_BUSY);
    assert(esp_vision_runtime_core_unload_model(f.runtime, id) == ESP_VISION_RUN_FAILED);
    f.fail_unload = false;
    assert(esp_vision_runtime_core_unload_model(f.runtime, id) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_core_load_model(f.runtime, id) == ESP_VISION_RUN_OK);
    esp_vision_runtime_plan_t p = plan(id);
    bind_source(&f, &p);
    f.event_count = 0;
    esp_vision_input_t image = input(&f);
    image.has_seed = true;
    image.seed = (esp_vision_region_t) {
        0, 0, 1, 1
    };
    esp_vision_request_id_t request;
    assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &request) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_core_step(f.runtime)); // Select the request.
    assert(esp_vision_runtime_core_step(f.runtime)); // Initialize state.
    f.fail_reset = true;
    steps(&f);
    events(&f);
    assert(f.released == 1 && f.events[0].cleanup_status == ESP_VISION_RUN_FAILED);
    assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &request) == ESP_VISION_RUN_BUSY);
    assert(esp_vision_runtime_core_stop(f.runtime, &request) == ESP_VISION_RUN_OK);
    steps(&f);
    events(&f);
    assert(f.events[1].status == ESP_VISION_RUN_FAILED);
    assert(esp_vision_runtime_core_get_phase(f.runtime) == ESP_VISION_PHASE_STOPPING);
    assert(esp_vision_runtime_core_unload_model(f.runtime, id) == ESP_VISION_RUN_BUSY);
    f.fail_reset = false;
    stop_runtime(&f);
    assert(f.stops == 1 && f.released == 1);
    assert(esp_vision_runtime_core_close(f.runtime, &request) == ESP_VISION_RUN_OK);
    steps(&f);
    events(&f);
    f.fail_unload = true;
    assert(esp_vision_runtime_core_destroy(f.runtime) == ESP_VISION_RUN_FAILED);
    f.fail_unload = false;
    assert(esp_vision_runtime_core_destroy(f.runtime) == ESP_VISION_RUN_OK);
    assert(!pthread_mutex_destroy(&f.mutex));
}

static void test_result_publication_and_completion_origin(void)
{
    for (int corrupt = 0; corrupt <= 5; ++corrupt) {
        fixture_t f;
        setup(&f);
        f.corrupt_output = corrupt;
        f.result_kind = corrupt == 5 ? ESP_VISION_RESULT_TENSORS : ESP_VISION_RESULT_DETECTIONS;
        esp_vision_runtime_plan_t p = plan(model(&f, false));
        bind_source(&f, &p);
        f.event_count = 0;
        esp_vision_input_t image = input(&f);
        esp_vision_request_id_t id;
        assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &id) == ESP_VISION_RUN_OK);
        steps(&f);
        events(&f);
        assert(f.events[0].origin == ESP_VISION_COMPLETION_SUBMIT && f.events[0].epoch == f.epoch);
        assert(f.events[0].source_epoch == 0);
        assert(f.last_call.status == (corrupt ? ESP_VISION_RUN_FAILED : ESP_VISION_RUN_OK));
        assert(f.last_call.output.capacity == p.stages[0].output_bytes);
        if (corrupt) {
            assert(f.last_call.output.bytes == 0 && f.last_call.output.count == 0);
        } else {
            assert(esp_vision_runtime_core_offer(f.runtime, f.epoch, &image) == ESP_VISION_RUN_OK);
            steps(&f);
            events(&f);
            assert(f.events[1].origin == ESP_VISION_COMPLETION_OFFER && f.events[1].epoch == f.epoch);
            assert(f.events[1].source_epoch == 0 && f.released == 2);
        }
        teardown(&f);
    }
}

static int stateless_unload_calls;
static esp_vision_run_status_t stateless_load(const void *config, size_t size, void **instance)
{
    (void)config;
    (void)size;
    *instance = NULL;
    return ESP_VISION_RUN_OK;
}
static esp_vision_run_status_t stateless_unload(void **instance)
{
    assert(instance && !*instance);
    return ++stateless_unload_calls == 1 ? ESP_VISION_RUN_FAILED : ESP_VISION_RUN_OK;
}
static esp_vision_model_contract_t stateless_contract(void *instance)
{
    assert(!instance);
    return (esp_vision_model_contract_t) {
        1u << ESP_VISION_INPUT_GRAY8, ESP_VISION_RESULT_DETECTIONS
    };
}
static esp_vision_run_status_t stateless_run(void *instance, void *state, const esp_vision_input_t *input,
                                             const esp_vision_region_t *region,
                                             const esp_vision_model_parameters_t *parameters, esp_vision_output_t *output)
{
    (void)instance; (void)state; (void)input; (void)region; (void)parameters;
    output->bytes = output->count = 0;
    return ESP_VISION_RUN_OK;
}
static void test_null_instance_cleanup_responsibility(void)
{
    fixture_t f;
    setup(&f);
    stateless_unload_calls = 0;
    esp_vision_model_operations_t ops = {
        .load = stateless_load, .unload = stateless_unload,
        .run = stateless_run, .contract = stateless_contract,
    };
    uint32_t id;
    assert(esp_vision_runtime_core_register_model(f.runtime, &ops, NULL, 0, &id) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_core_load_model(f.runtime, id) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_core_unload_model(f.runtime, id) == ESP_VISION_RUN_FAILED);
    assert(esp_vision_runtime_core_load_model(f.runtime, id) == ESP_VISION_RUN_BUSY);
    assert(esp_vision_runtime_core_unregister_model(f.runtime, id) == ESP_VISION_RUN_OK);
    assert(stateless_unload_calls == 2);
    teardown(&f);
}

typedef struct {
    fixture_t *fixture;
    uint8_t *pixels;
    unsigned readers;
} shared_owner_t;
static void release_runtime_reader(void *context)
{
    shared_owner_t *owner = context;
    assert(owner->pixels && owner->readers == 2);
    --owner->readers;
    released(owner->fixture);
}
static void test_independent_owner_outlives_stop(void)
{
    fixture_t f;
    setup(&f);
    esp_vision_runtime_plan_t p = plan(model(&f, false));
    bind_source(&f, &p);
    shared_owner_t owner = {.fixture = &f, .pixels = calloc(16, 1), .readers = 2};
    assert(owner.pixels);
    esp_vision_input_t image = input(&f);
    image.data = owner.pixels;
    image.release = release_runtime_reader;
    image.release_context = &owner;
    esp_vision_request_id_t id;
    assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &id) == ESP_VISION_RUN_OK);
    steps(&f);
    events(&f);
    stop_runtime(&f);
    // The source is quiet, but an independent simulated display reader still
    // owns a lease. Runtime stop ended its own borrow, not physical ownership.
    assert(f.released == 1 && owner.readers == 1 && owner.pixels[0] == 0);
    --owner.readers; // Delayed display/DMA completion, after stop returned.
    assert(owner.readers == 0);
    free(owner.pixels);
    owner.pixels = NULL;
    teardown(&f);
}

static void test_strided_image_span(void)
{
    fixture_t f;
    setup(&f);
    esp_vision_runtime_plan_t p = plan(model(&f, false));
    bind_source(&f, &p);
    for (int rgb = 0; rgb < 2; ++rgb) {
        for (uint32_t rows = 1; rows <= 2; ++rows) {
            esp_vision_input_t image = input(&f);
            image.kind = rgb ? ESP_VISION_INPUT_RGB565 : ESP_VISION_INPUT_GRAY8;
            image.width = 2;
            image.height = rows;
            image.stride = 8;
            // A cropped/padded view ends at the last valid pixel, rather than
            // requiring storage for unused padding after the final row.
            image.bytes = (rows - 1) * image.stride + (rgb ? 4 : 2);
            esp_vision_request_id_t id = 42;
            int returned = f.released;
            --image.bytes;
            assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &id) == ESP_VISION_RUN_INVALID);
            assert(esp_vision_runtime_core_offer(f.runtime, f.epoch, &image) == ESP_VISION_RUN_INVALID);
            assert(id == 42 && f.released == returned);
            ++image.bytes;
            assert(esp_vision_runtime_core_submit(f.runtime, &image, NULL, &id) == ESP_VISION_RUN_OK);
            steps(&f);
            events(&f);
            assert(esp_vision_runtime_core_offer(f.runtime, f.epoch, &image) == ESP_VISION_RUN_OK);
            steps(&f);
            events(&f);
            assert(f.released == returned + 2);
        }
    }
    esp_vision_input_t oversized = input(&f);
    oversized.height = oversized.stride = UINT32_MAX;
    esp_vision_request_id_t id;
    assert(esp_vision_runtime_core_submit(f.runtime, &oversized, NULL, &id) == ESP_VISION_RUN_INVALID);
    assert(f.released == 8 && f.calls == 8);
    teardown(&f);
}

int main(void)
{
    test_cascade_and_backpressure();
    test_serial_switch();
    test_idle_and_closed_admission();
    test_stop_during_operation();
    test_seed_failure_not_retried();
    test_start_serialization_and_failure();
    test_stop_waits_for_concurrent_return();
    test_stop_cancels_job_tail();
    test_partial_allocation_cleanup();
    test_plan_contract_rejection();
    test_failure_policy();
    test_load_failure_releases_instance_and_allows_retry();
    test_initialization_failure_policy();
    test_failed_cleanup_retains_resources_for_retry();
    test_result_publication_and_completion_origin();
    test_null_instance_cleanup_responsibility();
    test_independent_owner_outlives_stop();
    test_strided_image_span();
    puts("native runtime: eighteen lifecycle/contract scenarios passed");
    return 0;
}
