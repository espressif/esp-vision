/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "vision_runtime_internal.h"

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef enum { SLOT_FREE, SLOT_QUEUED, SLOT_RUNNING, SLOT_COMPLETE, SLOT_DISPATCH } slot_state_t;
typedef struct {
    bool registered, loaded, cleanup_pending;
    size_t uses;
    esp_vision_model_operations_t operations;
    void *configuration, *instance;
    size_t configuration_size, state_size;
    esp_vision_model_contract_t contract;
} model_t;
typedef struct {
    slot_state_t state;
    bool cancel, continuous;
    esp_vision_input_t input;
    esp_vision_runtime_plan_t plan;
    esp_vision_runtime_completion_t completion;
    esp_vision_stage_result_t *calls;
    uint8_t *result;
    size_t used, stage, target;
} request_t;

struct esp_vision_runtime_core {
    esp_vision_runtime_core_config_t configuration;
    model_t models[ESP_VISION_RUNTIME_MAX_MODELS];
    request_t *requests;
    size_t *queue, *events;
    size_t queued, event_count, current, returning;
    esp_vision_request_id_t next_id;
    uint32_t next_epoch, epoch;
    esp_vision_runtime_phase_t state;
    bool source_stopping, cleanup_failed;
    bool prefer_once, has_latest, dispatching;
    esp_vision_input_t latest;
    esp_vision_runtime_source_t source;
    esp_vision_runtime_plan_t plan;
    uint8_t *binding_state, *job_state;
    bool initialized[ESP_VISION_RUNTIME_MAX_STAGES];
    bool once_initialized[ESP_VISION_RUNTIME_MAX_STAGES];
    bool state_dirty[ESP_VISION_RUNTIME_MAX_STAGES];
    bool once_dirty[ESP_VISION_RUNTIME_MAX_STAGES];
    bool seeded[ESP_VISION_RUNTIME_MAX_STAGES];
    esp_vision_region_t seeds[ESP_VISION_RUNTIME_MAX_STAGES];
};

#define NO_REQUEST SIZE_MAX
#define CONTROL_SLOT(r) ((r)->configuration.completion_count)

static void lock_runtime(esp_vision_runtime_core_t *r)
{
    r->configuration.lock(r->configuration.context);
}
static void unlock_runtime(esp_vision_runtime_core_t *r)
{
    r->configuration.unlock(r->configuration.context);
}
static void wake_runtime(esp_vision_runtime_core_t *r)
{
    if (r->configuration.wake) {
        r->configuration.wake(r->configuration.context);
    }
}
static size_t aligned(size_t bytes)
{
    return (bytes + 15u) & ~(size_t)15u;
}
static void *allocate(const esp_vision_runtime_core_config_t *config, size_t bytes, bool zero)
{
    void *pointer = config->allocate ? config->allocate(bytes, config->context) : malloc(bytes);
    if (pointer && zero) {
        memset(pointer, 0, bytes);
    }
    return pointer;
}
static void deallocate(const esp_vision_runtime_core_config_t *config, void *pointer)
{
    if (config->deallocate) {
        config->deallocate(pointer, config->context);
    } else {
        free(pointer);
    }
}
static void release_input(esp_vision_input_t *input)
{
    if (input->release) {
        input->release(input->release_context);
    }
    memset(input, 0, sizeof(*input));
}
static bool valid_input(const esp_vision_input_t *input)
{
    if (!input || !input->data || !input->bytes) {
        return false;
    }
    if (input->kind == ESP_VISION_INPUT_TENSORS) {
        if (!input->tensor_count || !input->tensors) {
            return false;
        }
        for (size_t i = 0; i < input->tensor_count; ++i) {
            const esp_vision_tensor_view_t *t = &input->tensors[i];
            if (!t->rank || t->rank > 4 || t->offset > input->bytes ||
                    t->bytes > input->bytes - t->offset) {
                return false;
            }
        }
        return true;
    }
    size_t bpp = input->kind == ESP_VISION_INPUT_RGB565 ? 2 : 1;
    if ((input->kind != ESP_VISION_INPUT_RGB565 && input->kind != ESP_VISION_INPUT_GRAY8) ||
            !input->width || !input->height || input->width > SIZE_MAX / bpp) {
        return false;
    }
    size_t row_bytes = input->width * bpp;
    // Match the public Libs view: only the final row's pixels must be present.
    // Division checks the complete span without overflowing height * stride.
    return input->stride >= row_bytes && input->bytes >= row_bytes &&
           input->height - 1 <= (input->bytes - row_bytes) / input->stride;
}
static bool valid_region(const esp_vision_region_t *region)
{
    return region && isfinite(region->x) && isfinite(region->y) &&
           isfinite(region->width) && isfinite(region->height) &&
           region->x >= 0 && region->y >= 0 && region->width > 0 && region->height > 0 &&
           region->x + region->width <= 1.00001f && region->y + region->height <= 1.00001f;
}
static bool valid_output(const esp_vision_output_t *output, esp_vision_result_kind_t kind,
                         uint8_t *storage, size_t capacity)
{
    if (output->data != storage || output->capacity != capacity ||
            output->bytes > capacity || output->kind != kind) {
        return false;
    }
    size_t item_bytes = 0;
    switch (kind) {
    case ESP_VISION_RESULT_DETECTIONS:
    case ESP_VISION_RESULT_TRACKING:
    case ESP_VISION_RESULT_TEXT_REGIONS:
        item_bytes = sizeof(esp_vision_detection_t);
        break;
    case ESP_VISION_RESULT_CLASSIFICATION:
        item_bytes = sizeof(esp_vision_classification_result_t);
        break;
    case ESP_VISION_RESULT_POSE:
        item_bytes = sizeof(esp_vision_pose_result_t);
        break;
    case ESP_VISION_RESULT_TEXT: {
        if (!output->count && !output->bytes) {
            return true;
        }
        esp_vision_text_result_t text;
        if (output->count != 1 || output->bytes < sizeof(text)) {
            return false;
        }
        memcpy(&text, storage, sizeof(text));
        return text.bytes == output->bytes - sizeof(text);
    }
    case ESP_VISION_RESULT_TENSORS:
        if (output->count > output->bytes / sizeof(esp_vision_tensor_view_t)) {
            return false;
        }
        for (uint32_t i = 0; i < output->count; ++i) {
            esp_vision_tensor_view_t tensor;
            memcpy(&tensor, storage + i * sizeof(tensor), sizeof(tensor));
            if (!tensor.rank || tensor.rank > 4 ||
                    tensor.offset < output->count * sizeof(tensor) ||
                    tensor.offset > output->bytes || tensor.bytes > output->bytes - tensor.offset) {
                return false;
            }
            size_t elements = 1;
            for (uint8_t d = 0; d < tensor.rank; ++d) {
                if (tensor.shape[d] <= 0 || (size_t)tensor.shape[d] > SIZE_MAX / elements) {
                    return false;
                }
                elements *= (size_t)tensor.shape[d];
            }
            size_t element_bytes;
            switch (tensor.dtype) {
            case 'b': case 'B': element_bytes = 1; break;
            case 'h': case 'H': element_bytes = 2; break;
            case 'i': case 'f': element_bytes = 4; break;
            default: return false;
            }
            if (elements > SIZE_MAX / element_bytes || elements * element_bytes != tensor.bytes) {
                return false;
            }
        }
        return true;
    default:
        return false;
    }
    if (output->count > output->bytes / item_bytes || output->count * item_bytes != output->bytes) {
        return false;
    }
    for (uint32_t i = 0; i < output->count; ++i) {
        if (kind == ESP_VISION_RESULT_CLASSIFICATION) {
            esp_vision_classification_result_t value;
            memcpy(&value, storage + i * item_bytes, sizeof(value));
            if (!memchr(value.label, 0, sizeof(value.label))) {
                return false;
            }
        } else if (kind == ESP_VISION_RESULT_POSE) {
            esp_vision_pose_result_t value;
            memcpy(&value, storage + i * item_bytes, sizeof(value));
            if (value.keypoint_count > 17) {
                return false;
            }
        }
    }
    return true;
}
static esp_vision_run_status_t validate_plan(esp_vision_runtime_core_t *r, const esp_vision_runtime_plan_t *plan)
{
    if (!plan || !plan->stage_count || plan->stage_count > ESP_VISION_RUNTIME_MAX_STAGES) {
        return ESP_VISION_RUN_INVALID;
    }
    size_t output = 0, calls = 0, state = 0;
    for (size_t i = 0; i < plan->stage_count; ++i) {
        const esp_vision_runtime_stage_t *s = &plan->stages[i];
        if (!s->model || s->model > ESP_VISION_RUNTIME_MAX_MODELS ||
                s->input_stage < -1 || s->input_stage >= (int)i || !s->max_targets ||
                s->output_bytes > r->configuration.result_bytes || s->output_bytes > SIZE_MAX - 15) {
            return ESP_VISION_RUN_INVALID;
        }
        model_t *m = &r->models[s->model - 1];
        if (!m->loaded) {
            return ESP_VISION_RUN_NOT_READY;
        }
        if (!isfinite(s->parameters.score) || !isfinite(s->parameters.nms) ||
                s->parameters.score < 0 || s->parameters.score > 1 ||
                s->parameters.nms < 0 || s->parameters.nms > 1) {
            return ESP_VISION_RUN_INVALID;
        }
        if (s->input_stage >= 0) {
            model_t *parent = &r->models[plan->stages[s->input_stage].model - 1];
            if (!s->select && parent->contract.result_kind != ESP_VISION_RESULT_DETECTIONS &&
                    parent->contract.result_kind != ESP_VISION_RESULT_TEXT_REGIONS) {
                return ESP_VISION_RUN_UNSUPPORTED;
            }
            if (!(m->contract.input_kinds & ((1u << ESP_VISION_INPUT_RGB565) | (1u << ESP_VISION_INPUT_GRAY8)))) {
                return ESP_VISION_RUN_UNSUPPORTED;
            }
        }
        // One state is owned by each stage. Tracking multiple identities needs
        // separate stages/bindings, not silent reuse of one target's history.
        if (m->state_size && (s->input_stage != -1 || s->max_targets != 1)) {
            return ESP_VISION_RUN_UNSUPPORTED;
        }
        size_t per_call = aligned(s->output_bytes);
        if (per_call && s->max_targets > (r->configuration.result_bytes - output) / per_call) {
            return ESP_VISION_RUN_NO_MEMORY;
        }
        output += per_call * s->max_targets;
        calls += s->max_targets;
        if (m->state_size > SIZE_MAX - 15 || aligned(m->state_size) > r->configuration.state_bytes - state) {
            return ESP_VISION_RUN_NO_MEMORY;
        }
        state += aligned(m->state_size);
    }
    return calls <= r->configuration.max_calls ? ESP_VISION_RUN_OK : ESP_VISION_RUN_NO_MEMORY;
}
static bool plan_accepts_input(esp_vision_runtime_core_t *r, const esp_vision_runtime_plan_t *plan,
                               esp_vision_input_kind_t kind)
{
    for (size_t i = 0; i < plan->stage_count; ++i) {
        if (!(r->models[plan->stages[i].model - 1].contract.input_kinds & (1u << kind))) {
            return false;
        }
    }
    return true;
}
static void use_plan(esp_vision_runtime_core_t *r, const esp_vision_runtime_plan_t *plan, bool acquire)
{
    for (size_t i = 0; i < plan->stage_count; ++i) {
        model_t *m = &r->models[plan->stages[i].model - 1];
        if (acquire) {
            ++m->uses;
        } else {
            assert(m->uses);
            --m->uses;
        }
    }
}
static void *stage_state(esp_vision_runtime_core_t *r, const esp_vision_runtime_plan_t *plan,
                         size_t stage, uint8_t *memory)
{
    size_t offset = 0;
    for (size_t i = 0; i < stage; ++i) {
        offset += aligned(r->models[plan->stages[i].model - 1].state_size);
    }
    return memory ? memory + offset : NULL;
}
static esp_vision_run_status_t reset_states(esp_vision_runtime_core_t *r, const esp_vision_runtime_plan_t *plan,
                                            uint8_t *memory, bool *initialized, bool *dirty)
{
    esp_vision_run_status_t result = ESP_VISION_RUN_OK;
    for (size_t i = 0; i < plan->stage_count; ++i) {
        model_t *m = &r->models[plan->stages[i].model - 1];
        if (m->state_size && dirty[i]) {
            void *state = stage_state(r, plan, i, memory);
            esp_vision_run_status_t status = m->operations.reset(m->instance, state);
            if (status != ESP_VISION_RUN_OK) {
                if (result == ESP_VISION_RUN_OK) {
                    result = status;
                }
                continue;
            }
            memset(state, 0, m->state_size);
        }
        initialized[i] = false;
        dirty[i] = false;
    }
    return result;
}
static void reserve_request(esp_vision_runtime_core_t *r, size_t index)
{
    request_t *q = &r->requests[index];
    uint8_t *result = q->result;
    esp_vision_stage_result_t *calls = q->calls;
    memset(q, 0, sizeof(*q));
    q->result = result;
    q->calls = calls;
    q->state = SLOT_QUEUED;
    q->completion.id = ++r->next_id;
    q->completion.calls = q->calls;
}
static void complete_locked(esp_vision_runtime_core_t *r, size_t index, esp_vision_run_status_t status)
{
    request_t *q = &r->requests[index];
    assert(q->state != SLOT_COMPLETE && q->state != SLOT_DISPATCH && q->state != SLOT_FREE);
    assert(r->event_count < r->configuration.completion_count + 1);
    q->completion.status = status;
    q->state = SLOT_COMPLETE;
    r->events[r->event_count++] = index;
}
static size_t free_request(esp_vision_runtime_core_t *r)
{
    for (size_t i = 0; i < r->configuration.completion_count; ++i) {
        if (r->requests[i].state == SLOT_FREE) {
            return i;
        }
    }
    return NO_REQUEST;
}

esp_vision_runtime_core_t *esp_vision_runtime_core_create(const esp_vision_runtime_core_config_t *config)
{
    if (!config || !config->queue_depth || !config->completion_count || !config->result_bytes ||
            !config->lock || !config->unlock || config->completion_count > 64 ||
            !config->max_calls || config->max_calls > ESP_VISION_RUNTIME_MAX_CALLS ||
            ((config->allocate == NULL) != (config->deallocate == NULL)) ||
            config->queue_depth > config->completion_count) {
        return NULL;
    }
    esp_vision_runtime_core_t *r = allocate(config, sizeof(*r), true);
    if (!r) {
        return NULL;
    }
    r->configuration = *config;
    r->current = NO_REQUEST;
    r->requests = allocate(config, (config->completion_count + 1) * sizeof(*r->requests), true);
    r->queue = allocate(config, config->queue_depth * sizeof(*r->queue), true);
    r->events = allocate(config, (config->completion_count + 1) * sizeof(*r->events), true);
    r->binding_state = config->state_bytes ? allocate(config, config->state_bytes, true) : NULL;
    r->job_state = config->state_bytes ? allocate(config, config->state_bytes, true) : NULL;
    bool good = r->requests && r->queue && r->events &&
                (!config->state_bytes || (r->binding_state && r->job_state));
    if (good) {
        for (size_t i = 0; i < config->completion_count; ++i) {
            r->requests[i].result = allocate(config, config->result_bytes, false);
            r->requests[i].calls = allocate(config, config->max_calls * sizeof(esp_vision_stage_result_t), true);
            good = good && r->requests[i].result && r->requests[i].calls;
        }
    }
    if (!good) {
        if (r->requests) {
            for (size_t i = 0; i < config->completion_count; ++i) {
                deallocate(config, r->requests[i].result);
                deallocate(config, r->requests[i].calls);
            }
        }
        deallocate(config, r->requests);
        deallocate(config, r->queue);
        deallocate(config, r->events);
        deallocate(config, r->binding_state);
        deallocate(config, r->job_state);
        deallocate(config, r);
        return NULL;
    }
    return r;
}

esp_vision_run_status_t esp_vision_runtime_core_register_model(esp_vision_runtime_core_t *r,
                                                               const esp_vision_model_operations_t *ops, const void *config, size_t size, uint32_t *id)
{
    if (!r || !ops || !ops->load || !ops->unload || !ops->run || !ops->contract || !id || (size && !config)) {
        return ESP_VISION_RUN_INVALID;
    }
    void *copy = size ? allocate(&r->configuration, size, false) : NULL;
    if (size && !copy) {
        return ESP_VISION_RUN_NO_MEMORY;
    }
    if (size) {
        memcpy(copy, config, size);
    }
    lock_runtime(r);
    if (r->state == ESP_VISION_PHASE_IDLE) {
        for (size_t i = 0; i < ESP_VISION_RUNTIME_MAX_MODELS; ++i) {
            if (!r->models[i].registered) {
                r->models[i] = (model_t) {
                    .registered = true, .operations = *ops,
                    .configuration = copy, .configuration_size = size
                };
                *id = (uint32_t)i + 1;
                unlock_runtime(r);
                return ESP_VISION_RUN_OK;
            }
        }
    }
    unlock_runtime(r);
    deallocate(&r->configuration, copy);
    return ESP_VISION_RUN_BUSY;
}

static model_t *get_model(esp_vision_runtime_core_t *r, uint32_t id)
{
    return r && id && id <= ESP_VISION_RUNTIME_MAX_MODELS && r->models[id - 1].registered ? &r->models[id - 1] : NULL;
}
static esp_vision_run_status_t unload_instance(model_t *m)
{
    // A partial unload invalidates execution even when it retains a handle.
    bool responsible = m->loaded || m->cleanup_pending || m->instance;
    m->loaded = false;
    if (!responsible) {
        return ESP_VISION_RUN_OK;
    }
    esp_vision_run_status_t status = m->operations.unload(&m->instance);
    if (status == ESP_VISION_RUN_OK && m->instance) {
        status = ESP_VISION_RUN_FAILED;
    }
    m->cleanup_pending = status != ESP_VISION_RUN_OK;
    return status;
}
esp_vision_run_status_t esp_vision_runtime_core_load_model(esp_vision_runtime_core_t *r, uint32_t id)
{
    model_t *m = get_model(r, id);
    if (!m) {
        return ESP_VISION_RUN_INVALID;
    }
    lock_runtime(r);
    bool unavailable = r->state != ESP_VISION_PHASE_IDLE;
    bool loaded = m->loaded;
    unlock_runtime(r);
    if (unavailable) {
        return ESP_VISION_RUN_BUSY;
    }
    if (loaded) {
        return ESP_VISION_RUN_OK;
    }
    if (m->instance || m->cleanup_pending) {
        return ESP_VISION_RUN_BUSY; // Retry unload of the retained partial model.
    }
    void *instance = NULL;
    esp_vision_run_status_t result = m->operations.load(m->configuration, m->configuration_size, &instance);
    m->instance = instance;
    // Stateless operations may legitimately use a NULL instance. An acquired
    // lifecycle still owns cleanup responsibility independently of its pointer.
    m->cleanup_pending = result == ESP_VISION_RUN_OK || instance != NULL;
    if (result != ESP_VISION_RUN_OK) {
        m->instance = instance;
        unload_instance(m);
        return result;
    }
    size_t bytes = m->operations.state_size ? m->operations.state_size(instance) : 0;
    esp_vision_model_contract_t contract = m->operations.contract(instance);
    if ((bytes && (!m->operations.initialize || !m->operations.reset)) || !contract.input_kinds ||
            contract.input_kinds & ~7u || (unsigned)contract.result_kind > ESP_VISION_RESULT_TENSORS) {
        m->instance = instance;
        unload_instance(m);
        return ESP_VISION_RUN_INVALID;
    }
    lock_runtime(r);
    if (r->state != ESP_VISION_PHASE_IDLE) {
        unlock_runtime(r);
        m->instance = instance;
        unload_instance(m);
        return ESP_VISION_RUN_CANCELLED;
    }
    m->instance = instance;
    m->state_size = bytes;
    m->contract = contract;
    m->loaded = true;
    m->cleanup_pending = false;
    unlock_runtime(r);
    return ESP_VISION_RUN_OK;
}
esp_vision_run_status_t esp_vision_runtime_core_unload_model(esp_vision_runtime_core_t *r, uint32_t id)
{
    model_t *m = get_model(r, id);
    if (!m) {
        return ESP_VISION_RUN_INVALID;
    }
    lock_runtime(r);
    if (r->state != ESP_VISION_PHASE_IDLE || m->uses) {
        unlock_runtime(r);
        return ESP_VISION_RUN_BUSY;
    }
    unlock_runtime(r);
    return unload_instance(m);
}
esp_vision_run_status_t esp_vision_runtime_core_unregister_model(esp_vision_runtime_core_t *r, uint32_t id)
{
    esp_vision_run_status_t status = esp_vision_runtime_core_unload_model(r, id);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }
    model_t *m = get_model(r, id);
    lock_runtime(r);
    void *configuration = m->configuration;
    memset(m, 0, sizeof(*m));
    unlock_runtime(r);
    deallocate(&r->configuration, configuration);
    return ESP_VISION_RUN_OK;
}

esp_vision_run_status_t esp_vision_runtime_core_bind(esp_vision_runtime_core_t *r,
                                                     const esp_vision_runtime_source_t *source, const esp_vision_runtime_plan_t *plan,
                                                     esp_vision_request_id_t *id)
{
    if (!source || !id) {
        return ESP_VISION_RUN_INVALID;
    }
    lock_runtime(r);
    if (r->state != ESP_VISION_PHASE_IDLE || r->requests[CONTROL_SLOT(r)].state != SLOT_FREE) {
        unlock_runtime(r);
        return ESP_VISION_RUN_BUSY;
    }
    esp_vision_run_status_t status = validate_plan(r, plan);
    if (status == ESP_VISION_RUN_OK) {
        reserve_request(r, CONTROL_SLOT(r));
        r->plan = *plan;
        use_plan(r, plan, true);
        r->source = *source;
        r->epoch = ++r->next_epoch;
        if (!r->epoch) {
            r->epoch = ++r->next_epoch;
        }
        r->state = ESP_VISION_PHASE_STARTING;
        *id = r->requests[CONTROL_SLOT(r)].completion.id;
    }
    unlock_runtime(r);
    wake_runtime(r);
    return status;
}
esp_vision_run_status_t esp_vision_runtime_core_offer(esp_vision_runtime_core_t *r, uint32_t epoch,
                                                      const esp_vision_input_t *input)
{
    if (!valid_input(input)) {
        return ESP_VISION_RUN_INVALID;
    }
    esp_vision_input_t old = {0};
    lock_runtime(r);
    if (r->state != ESP_VISION_PHASE_RUNNING || r->cleanup_failed || epoch != r->epoch ||
            (input->source_epoch && input->source_epoch != epoch)) {
        unlock_runtime(r);
        return ESP_VISION_RUN_NOT_READY;
    }
    if (!plan_accepts_input(r, &r->plan, input->kind)) {
        unlock_runtime(r);
        return ESP_VISION_RUN_UNSUPPORTED;
    }
    if (r->has_latest) {
        old = r->latest;
        ++r->returning;
    }
    r->latest = *input;
    r->has_latest = true;
    unlock_runtime(r);
    bool returning = old.data != NULL;
    if (old.release && r->configuration.release_replaced_offer) {
        r->configuration.release_replaced_offer(&old, r->configuration.context);
    } else {
        release_input(&old);
    }
    if (returning) {
        lock_runtime(r);
        --r->returning;
        unlock_runtime(r);
    }
    wake_runtime(r);
    return ESP_VISION_RUN_OK;
}
esp_vision_run_status_t esp_vision_runtime_core_submit(esp_vision_runtime_core_t *r,
                                                       const esp_vision_input_t *input, void *cookie,
                                                       esp_vision_request_id_t *id)
{
    if (!id || !valid_input(input) || (input->has_seed && !valid_region(&input->seed))) {
        return ESP_VISION_RUN_INVALID;
    }
    lock_runtime(r);
    size_t index = free_request(r);
    if (r->state != ESP_VISION_PHASE_RUNNING || r->cleanup_failed || r->queued == r->configuration.queue_depth || index == NO_REQUEST ||
            (input->source_epoch && input->source_epoch != r->epoch)) {
        unlock_runtime(r);
        return ESP_VISION_RUN_BUSY;
    }
    const esp_vision_runtime_plan_t *plan = &r->plan;
    esp_vision_run_status_t status = ESP_VISION_RUN_OK;
    if (status == ESP_VISION_RUN_OK && !plan_accepts_input(r, plan, input->kind)) {
        status = ESP_VISION_RUN_UNSUPPORTED;
    }
    if (status == ESP_VISION_RUN_OK) {
        for (size_t s = 0; s < plan->stage_count; ++s) {
            if (r->models[plan->stages[s].model - 1].state_size && !input->has_seed) {
                status = ESP_VISION_RUN_NOT_READY;
                break;
            }
        }
    }
    if (status == ESP_VISION_RUN_OK) {
        reserve_request(r, index);
        request_t *q = &r->requests[index];
        q->input = *input;
        q->plan = *plan;
        q->completion.cookie = cookie;
        q->completion.timestamp_us = input->timestamp_us;
        q->completion.source_epoch = input->source_epoch;
        q->completion.epoch = r->epoch;
        q->completion.origin = ESP_VISION_COMPLETION_SUBMIT;
        use_plan(r, plan, true);
        r->queue[r->queued++] = index;
        *id = q->completion.id;
    }
    unlock_runtime(r);
    wake_runtime(r);
    return status;
}
esp_vision_run_status_t esp_vision_runtime_core_seed(esp_vision_runtime_core_t *r, uint32_t epoch,
                                                     size_t stage, const esp_vision_region_t *region)
{
    if (!valid_region(region)) {
        return ESP_VISION_RUN_INVALID;
    }
    lock_runtime(r);
    if (r->state != ESP_VISION_PHASE_RUNNING || r->cleanup_failed || r->epoch != epoch || stage >= r->plan.stage_count ||
            !r->models[r->plan.stages[stage].model - 1].state_size) {
        unlock_runtime(r);
        return ESP_VISION_RUN_NOT_READY;
    }
    r->seeds[stage] = *region;
    r->seeded[stage] = true;
    unlock_runtime(r);
    wake_runtime(r);
    return ESP_VISION_RUN_OK;
}
esp_vision_run_status_t esp_vision_runtime_core_cancel(esp_vision_runtime_core_t *r, esp_vision_request_id_t id)
{
    lock_runtime(r);
    for (size_t i = 0; i < r->configuration.completion_count; ++i) {
        request_t *q = &r->requests[i];
        if (q->state != SLOT_FREE && q->completion.id == id) {
            if (q->state == SLOT_QUEUED || q->state == SLOT_RUNNING) {
                q->cancel = true;
            }
            unlock_runtime(r);
            wake_runtime(r);
            return ESP_VISION_RUN_OK;
        }
    }
    unlock_runtime(r);
    return ESP_VISION_RUN_INVALID;
}
esp_vision_runtime_phase_t esp_vision_runtime_core_get_phase(esp_vision_runtime_core_t *r)
{
    lock_runtime(r);
    esp_vision_runtime_phase_t state = r->state;
    unlock_runtime(r);
    return state;
}

esp_vision_run_status_t esp_vision_runtime_core_stop(esp_vision_runtime_core_t *r, esp_vision_request_id_t *id)
{
    if (!id) {
        return ESP_VISION_RUN_INVALID;
    }
    lock_runtime(r);
    if ((r->state != ESP_VISION_PHASE_RUNNING && r->state != ESP_VISION_PHASE_STOPPING) ||
            r->requests[CONTROL_SLOT(r)].state != SLOT_FREE) {
        unlock_runtime(r);
        return ESP_VISION_RUN_BUSY;
    }
    reserve_request(r, CONTROL_SLOT(r));
    *id = r->requests[CONTROL_SLOT(r)].completion.id;
    r->state = ESP_VISION_PHASE_STOPPING;
    for (size_t i = 0; i < r->configuration.completion_count; ++i) {
        request_t *q = &r->requests[i];
        if (q->state == SLOT_RUNNING || q->state == SLOT_QUEUED) {
            q->cancel = true;
        }
    }
    unlock_runtime(r);
    wake_runtime(r);
    return ESP_VISION_RUN_OK;
}

esp_vision_run_status_t esp_vision_runtime_core_close(esp_vision_runtime_core_t *r, esp_vision_request_id_t *id)
{
    if (!id) {
        return ESP_VISION_RUN_INVALID;
    }
    lock_runtime(r);
    if (r->state != ESP_VISION_PHASE_IDLE || r->requests[CONTROL_SLOT(r)].state != SLOT_FREE) {
        unlock_runtime(r);
        return ESP_VISION_RUN_BUSY;
    }
    reserve_request(r, CONTROL_SLOT(r));
    *id = r->requests[CONTROL_SLOT(r)].completion.id;
    r->state = ESP_VISION_PHASE_CLOSING;
    unlock_runtime(r);
    wake_runtime(r);
    return ESP_VISION_RUN_OK;
}

static void finish_job(esp_vision_runtime_core_t *r, size_t index, esp_vision_run_status_t status)
{
    request_t *q = &r->requests[index];
    if (!q->continuous) {
        q->completion.cleanup_status = reset_states(r, &q->plan, r->job_state, r->once_initialized, r->once_dirty);
        if (q->completion.cleanup_status != ESP_VISION_RUN_OK) {
            status = q->completion.cleanup_status;
            lock_runtime(r);
            r->cleanup_failed = true;
            unlock_runtime(r);
        }
    }
    release_input(&q->input);
    lock_runtime(r);
    // The last operation and its buffer return belong to the request. A stop
    // observed during either wins over an otherwise successful completion.
    if (q->cancel) {
        status = ESP_VISION_RUN_CANCELLED;
    }
    use_plan(r, &q->plan, false);
    r->current = NO_REQUEST;
    complete_locked(r, index, status);
    unlock_runtime(r);
}

static bool select_region(request_t *q, esp_vision_runtime_stage_t *stage,
                          esp_vision_region_t *region)
{
    if (stage->input_stage < 0) {
        *region = (esp_vision_region_t) {
            0, 0, 1, 1
        };
        return q->target == 0;
    }
    uint32_t offset = 0;
    for (size_t i = 0; i < q->completion.call_count; ++i) {
        esp_vision_stage_result_t *parent = &q->calls[i];
        if (parent->stage != stage->input_stage || parent->status != ESP_VISION_RUN_OK) {
            continue;
        }
        // Each upstream invocation contributes zero or more regions. The stage
        // target budget is shared across all upstream invocations.
        uint32_t candidates = stage->select ? stage->max_targets : parent->output.count;
        for (uint32_t j = 0; j < candidates; ++j) {
            bool found;
            if (stage->select) {
                found = stage->select(&parent->output, j, region, stage->select_context);
            } else {
                found = (parent->output.kind == ESP_VISION_RESULT_DETECTIONS ||
                         parent->output.kind == ESP_VISION_RESULT_TEXT_REGIONS) &&
                        j < parent->output.count &&
                        j < parent->output.bytes / sizeof(esp_vision_detection_t);
                if (found) {
                    const esp_vision_detection_t *detection = &((const esp_vision_detection_t *)parent->output.data)[j];
                    if (stage->filter_category && detection->category != stage->category) {
                        continue;
                    }
                    *region = detection->region;
                }
            }
            if (!found) {
                break;
            }
            if (offset++ == q->target) {
                return true;
            }
        }
    }
    return false;
}

static void skip_remaining_stages(request_t *q)
{
    for (size_t i = q->stage + 1; i < q->plan.stage_count; ++i) {
        q->completion.skipped_stages |= 1u << i;
    }
    q->stage = q->plan.stage_count;
    q->target = 0;
}
static bool step_job(esp_vision_runtime_core_t *r, size_t index)
{
    request_t *q = &r->requests[index];
    lock_runtime(r);
    bool cancel = q->cancel;
    unlock_runtime(r);
    if (cancel || q->stage == q->plan.stage_count) {
        esp_vision_run_status_t status = q->completion.failed_stages || q->completion.unready_stages ?
                                         ESP_VISION_RUN_PARTIAL : ESP_VISION_RUN_OK;
        finish_job(r, index, cancel ? ESP_VISION_RUN_CANCELLED : status);
        return true;
    }
    esp_vision_runtime_stage_t *s = &q->plan.stages[q->stage];
    uint32_t bit = 1u << q->stage;
    esp_vision_region_t region;
    if (q->target == s->max_targets || !select_region(q, s, &region)) {
        if (!q->target) {
            q->completion.skipped_stages |= bit;
        } else if (!(q->completion.failed_stages & bit)) {
            q->completion.completed_stages |= bit;
        }
        ++q->stage;
        q->target = 0;
        return true;
    }
    model_t *m = &r->models[s->model - 1];
    lock_runtime(r);
    cancel = q->cancel;
    unlock_runtime(r);
    if (cancel) {
        finish_job(r, index, ESP_VISION_RUN_CANCELLED);
        return true;
    }
    uint8_t *memory = q->continuous ? r->binding_state : r->job_state;
    bool *initialized = q->continuous ? r->initialized : r->once_initialized;
    bool *dirty = q->continuous ? r->state_dirty : r->once_dirty;
    void *state = stage_state(r, &q->plan, q->stage, memory);
    if (m->state_size) {
        esp_vision_region_t seed;
        lock_runtime(r);
        bool seed_pending = q->continuous ? r->seeded[q->stage] : !initialized[q->stage];
        if (seed_pending) {
            seed = q->continuous ? r->seeds[q->stage] : q->input.seed;
            if (q->continuous) {
                r->seeded[q->stage] = false;
            }
        }
        unlock_runtime(r);
        if (seed_pending) {
            esp_vision_run_status_t status = m->operations.reset(m->instance, state);
            initialized[q->stage] = false;
            if (status == ESP_VISION_RUN_OK) {
                memset(state, 0, m->state_size);
                dirty[q->stage] = true;
                status = m->operations.initialize(m->instance, state, &q->input, &seed);
            } else {
                dirty[q->stage] = true;
                q->completion.cleanup_status = status;
                lock_runtime(r);
                r->cleanup_failed = true;
                unlock_runtime(r);
            }
            initialized[q->stage] = status == ESP_VISION_RUN_OK;
            if (!initialized[q->stage]) {
                q->calls[q->completion.call_count++] = (esp_vision_stage_result_t) {
                    .stage = q->stage, .target = q->target, .status = status
                };
                q->completion.failed_stages |= bit;
                q->completion.needs_init |= bit;
                if (!s->continue_on_error || q->completion.cleanup_status != ESP_VISION_RUN_OK) {
                    skip_remaining_stages(q);
                } else {
                    ++q->stage;
                    q->target = 0;
                }
            }
            return true;
        }
        if (!initialized[q->stage]) {
            q->completion.unready_stages |= bit;
            q->completion.needs_init |= bit;
            ++q->stage;
            q->target = 0;
            return true;
        }
    }
    esp_vision_stage_result_t *call = &q->calls[q->completion.call_count++];
    *call = (esp_vision_stage_result_t) {
        .stage = q->stage, .target = q->target,
        .output = {.data = q->result + q->used, .capacity = s->output_bytes,
                   .kind = m->contract.result_kind
                  }
    };
    uint8_t *storage = call->output.data;
    q->used += aligned(s->output_bytes);
    call->status = valid_region(&region) ? m->operations.run(m->instance, state, &q->input,
                                                             &region, &s->parameters, &call->output) : ESP_VISION_RUN_INVALID;
    if (call->status == ESP_VISION_RUN_OK &&
            !valid_output(&call->output, m->contract.result_kind, storage, s->output_bytes)) {
        call->status = ESP_VISION_RUN_FAILED;
    }
    // Never publish a pointer/capacity supplied by a model or expose partial
    // output on failure, including a failed validation of nested descriptors.
    call->output.data = storage;
    call->output.capacity = s->output_bytes;
    call->output.kind = m->contract.result_kind;
    if (call->status != ESP_VISION_RUN_OK) {
        call->output.bytes = call->output.count = 0;
        call->output.truncated = false;
    }
    ++q->target;
    if (call->status != ESP_VISION_RUN_OK) {
        q->completion.failed_stages |= bit;
        if (m->state_size && call->status == ESP_VISION_RUN_NOT_READY) {
            initialized[q->stage] = false;
            q->completion.needs_init |= bit;
        }
        if (!s->continue_on_error) {
            skip_remaining_stages(q);
        }
    }
    return true;
}

// Called only by the executor. Producer callbacks and request acceptance may
// run concurrently; every snapshot or transfer of their state is locked.
bool esp_vision_runtime_core_step(esp_vision_runtime_core_t *r)
{
    lock_runtime(r);
    if (r->state == ESP_VISION_PHASE_CLOSING) {
        r->state = ESP_VISION_PHASE_CLOSED;
        complete_locked(r, CONTROL_SLOT(r), ESP_VISION_RUN_OK);
        unlock_runtime(r);
        return true;
    }
    if (r->state == ESP_VISION_PHASE_STARTING) {
        esp_vision_runtime_source_t source = r->source;
        uint32_t epoch = r->epoch;
        unlock_runtime(r);
        esp_vision_run_status_t status = source.start ? source.start(source.context, epoch) : ESP_VISION_RUN_OK;
        lock_runtime(r);
        request_t *q = &r->requests[CONTROL_SLOT(r)];
        if (status != ESP_VISION_RUN_OK) {
            // Failed startup uses exactly the same drain path as stop.
            q->completion.status = status;
            r->state = ESP_VISION_PHASE_STOPPING;
        } else {
            r->state = ESP_VISION_PHASE_RUNNING;
            q->completion.source_epoch = epoch;
            for (size_t i = 0; i < r->plan.stage_count; ++i) {
                if (r->models[r->plan.stages[i].model - 1].state_size) {
                    q->completion.needs_init |= 1u << i;
                }
            }
            complete_locked(r, CONTROL_SLOT(r), ESP_VISION_RUN_OK);
        }
        unlock_runtime(r);
        return true;
    }
    if (r->current != NO_REQUEST) {
        size_t current = r->current;
        unlock_runtime(r);
        return step_job(r, current);
    }
    if (r->state == ESP_VISION_PHASE_STOPPING) {
        if (r->requests[CONTROL_SLOT(r)].state != SLOT_QUEUED) {
            // A cleanup error is observable, not a busy loop or dropped state.
            // A new synchronous stop command explicitly retries the cleanup.
            unlock_runtime(r);
            return false;
        }
        if (r->has_latest) {
            esp_vision_input_t input = r->latest;
            r->has_latest = false;
            ++r->returning;
            unlock_runtime(r);
            release_input(&input);
            lock_runtime(r);
            --r->returning;
            unlock_runtime(r);
            return true;
        }
        if (r->queued) {
            size_t index = r->queue[0];
            memmove(r->queue, r->queue + 1, --r->queued * sizeof(*r->queue));
            r->current = index;
            r->requests[index].state = SLOT_RUNNING;
            unlock_runtime(r);
            return true;
        }
        if (!r->source_stopping) {
            r->source_stopping = true;
            esp_vision_runtime_source_t source = r->source;
            unlock_runtime(r);
            if (source.stop) {
                source.stop(source.context);
            }
            return true;
        }
        if (r->returning) {
            unlock_runtime(r);
            return false;
        }
        esp_vision_runtime_source_t source = r->source;
        unlock_runtime(r);
        if (source.quiescent && !source.quiescent(source.context)) {
            return false;
        }
        esp_vision_run_status_t once = reset_states(r, &r->plan, r->job_state, r->once_initialized, r->once_dirty);
        esp_vision_run_status_t binding = reset_states(r, &r->plan, r->binding_state, r->initialized, r->state_dirty);
        lock_runtime(r);
        request_t *q = &r->requests[CONTROL_SLOT(r)];
        esp_vision_run_status_t cleanup = once != ESP_VISION_RUN_OK ? once : binding;
        if (cleanup != ESP_VISION_RUN_OK) {
            r->cleanup_failed = true;
            q->completion.cleanup_status = cleanup;
            complete_locked(r, CONTROL_SLOT(r), cleanup);
            unlock_runtime(r);
            return true;
        }
        r->cleanup_failed = false;
        use_plan(r, &r->plan, false);
        memset(&r->plan, 0, sizeof(r->plan));
        memset(&r->source, 0, sizeof(r->source));
        memset(r->seeded, 0, sizeof(r->seeded));
        r->source_stopping = false;
        r->state = ESP_VISION_PHASE_IDLE;
        complete_locked(r, CONTROL_SLOT(r), q->completion.status);
        unlock_runtime(r);
        return true;
    }
    if (r->state != ESP_VISION_PHASE_RUNNING || r->cleanup_failed) {
        unlock_runtime(r);
        return false;
    }
    // Alternate a waiting one-shot and the newest continuous frame. Retained
    // results impose backpressure; no result or frame pool grows at runtime.
    size_t index = NO_REQUEST;
    bool latest = r->has_latest && free_request(r) != NO_REQUEST;
    if (r->queued && (r->prefer_once || !latest)) {
        index = r->queue[0];
        memmove(r->queue, r->queue + 1, --r->queued * sizeof(*r->queue));
        r->prefer_once = false;
    } else if (latest) {
        index = free_request(r);
        reserve_request(r, index);
        request_t *q = &r->requests[index];
        q->continuous = true;
        q->input = r->latest;
        q->plan = r->plan;
        q->completion.timestamp_us = q->input.timestamp_us;
        q->completion.source_epoch = q->input.source_epoch;
        q->completion.epoch = r->epoch;
        q->completion.origin = ESP_VISION_COMPLETION_OFFER;
        use_plan(r, &q->plan, true);
        r->has_latest = false;
        r->prefer_once = true;
    }
    if (index != NO_REQUEST) {
        r->requests[index].state = SLOT_RUNNING;
        r->current = index;
    }
    unlock_runtime(r);
    return index != NO_REQUEST;
}

bool esp_vision_runtime_core_dispatch(esp_vision_runtime_core_t *r,
                                      void (*callback)(const esp_vision_runtime_completion_t *, void *), void *context)
{
    if (!callback) {
        return false;
    }
    lock_runtime(r);
    if (r->dispatching || !r->event_count) {
        unlock_runtime(r);
        return false;
    }
    size_t position = 0;
    while (position < r->event_count && r->events[position] == CONTROL_SLOT(r)) {
        ++position;
    }
    if (position == r->event_count) {
        unlock_runtime(r);
        return false;
    }
    size_t index = r->events[position];
    memmove(r->events + position, r->events + position + 1,
            (r->event_count - position - 1) * sizeof(*r->events));
    --r->event_count;
    request_t *q = &r->requests[index];
    q->state = SLOT_DISPATCH;
    r->dispatching = true;
    unlock_runtime(r);
    callback(&q->completion, context);
    lock_runtime(r);
    r->dispatching = false;
    q->state = SLOT_FREE;
    unlock_runtime(r);
    wake_runtime(r);
    return true;
}

esp_vision_run_status_t esp_vision_runtime_core_destroy(esp_vision_runtime_core_t *r)
{
    if (!r) {
        return ESP_VISION_RUN_INVALID;
    }
    lock_runtime(r);
    bool busy = r->state != ESP_VISION_PHASE_CLOSED || r->dispatching || r->event_count || r->returning;
    for (size_t i = 0; i < r->configuration.completion_count + 1; ++i) {
        busy |= r->requests[i].state != SLOT_FREE;
    }
    unlock_runtime(r);
    if (busy) {
        return ESP_VISION_RUN_BUSY;
    }
    for (size_t i = 0; i < ESP_VISION_RUNTIME_MAX_MODELS; ++i) {
        esp_vision_run_status_t status = unload_instance(&r->models[i]);
        if (status != ESP_VISION_RUN_OK) {
            return status;
        }
    }
    for (size_t i = 0; i < ESP_VISION_RUNTIME_MAX_MODELS; ++i) {
        deallocate(&r->configuration, r->models[i].configuration);
    }
    for (size_t i = 0; i < r->configuration.completion_count; ++i) {
        deallocate(&r->configuration, r->requests[i].result);
        deallocate(&r->configuration, r->requests[i].calls);
    }
    deallocate(&r->configuration, r->binding_state);
    deallocate(&r->configuration, r->job_state);
    deallocate(&r->configuration, r->queue);
    deallocate(&r->configuration, r->events);
    deallocate(&r->configuration, r->requests);
    deallocate(&r->configuration, r);
    return ESP_VISION_RUN_OK;
}

bool esp_vision_runtime_core_take_control(esp_vision_runtime_core_t *r,
                                          esp_vision_runtime_completion_t *completion)
{
    lock_runtime(r);
    size_t slot = CONTROL_SLOT(r);
    if (r->requests[slot].state != SLOT_COMPLETE) {
        unlock_runtime(r);
        return false;
    }
    size_t i = 0;
    while (i < r->event_count && r->events[i] != slot) {
        ++i;
    }
    assert(i < r->event_count);
    *completion = r->requests[slot].completion;
    memmove(r->events + i, r->events + i + 1, (r->event_count - i - 1) * sizeof(*r->events));
    --r->event_count;
    r->requests[slot].state = SLOT_FREE;
    unlock_runtime(r);
    return true;
}
