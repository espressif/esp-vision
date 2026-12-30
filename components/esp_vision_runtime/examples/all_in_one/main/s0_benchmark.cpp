/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "s0_benchmark.h"
#include "s0_metrics.h"
#include "s0_trace.h"
#include "esp_vision_runtime.h"
#include "vision_models.h"
#include "rom_vfs.h"
#include "tensor_metadata.h"
#include "sdkconfig.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <atomic>
#include <cstdio>
#include <cstring>

namespace {
constexpr size_t INPUT_BYTES = 160 * 120 * 2;
constexpr uint32_t TIMEOUT_MS = 30000;
constexpr esp_vision_region_t SEED = {.25f, .25f, .5f, .5f};
struct Case {
    const char *name;
    esp_vision_model_family_t family;
    const char *files[3];
};
const Case CASES[] = {
    {"face", ESP_VISION_MODEL_ESPDET, {"face.espdl"}},
    {"cat", ESP_VISION_MODEL_ESPDET, {"cat.espdl"}},
    {"cat_dog", ESP_VISION_MODEL_ESPDET, {"cat_dog.espdl"}},
    {"dog", ESP_VISION_MODEL_ESPDET, {"dog.espdl"}},
    {"hand", ESP_VISION_MODEL_ESPDET, {"hand.espdl"}},
    {"hardhat", ESP_VISION_MODEL_ESPDET, {"hardhat.espdl"}},
    {"pedestrian", ESP_VISION_MODEL_PEDESTRIAN, {"pedestrian.espdl"}},
    {"yolo", ESP_VISION_MODEL_YOLO11, {"yolo.espdl"}},
    {"raw", ESP_VISION_MODEL_ESPDL, {"yolo.espdl"}},
    {"pose", ESP_VISION_MODEL_POSE, {"pose.espdl"}},
    {"track", ESP_VISION_MODEL_NANOTRACK, {"template.espdl", "search.espdl", "head.espdl"}},
    {"ocr_det", ESP_VISION_MODEL_OCR_DET, {"ocr_det.espdl"}},
    {"ocr_rec", ESP_VISION_MODEL_OCR_REC, {"ocr_rec.espdl"}},
    {"sine", ESP_VISION_MODEL_TFLITE, {"sine.tflite"}},
    {"person", ESP_VISION_MODEL_TFLITE, {"person.tflite"}},
    {"imagenet", ESP_VISION_MODEL_IMAGENET, {"imagenet_cls_mobilenetv2_s8_v1.espdl"}},
};
struct Slot {
    uint8_t *data = nullptr;
    esp_vision_tensor_view_t tensors[8] = {};
    std::atomic<bool> busy{false};
    std::atomic<unsigned> released{0};
    unsigned accepted = 0;
};
struct Invocation {
    std::atomic<uint32_t> begin{0}, end{0}, serial{0};
    std::atomic<bool> active{false};
    std::atomic<unsigned> kind{0}; // 1=initialize, 2=run; timestamps modulo 2^32 us.
};
struct FixedSample {
    uint32_t arrival_us = 0, admission_us = 0, observed_us = 0;
    esp_vision_request_id_t id = 0;
    int status = ESP_VISION_RUN_BUSY;
    bool accepted = false, completed = false;
};
static FixedSample fixed_samples[CONFIG_NATIVE_S0_FIXED_RATE_FRAMES];
struct CallbackLoad {
    std::atomic<unsigned> release_ms{0}, stop_ms{0}, tail_ms{0};
    std::atomic<uint32_t> release_begin{0}, release_end{0}, stop_begin{0}, stop_end{0}, tail_start{0};
    std::atomic<unsigned> releases{0}, starts{0}, stops{0}, quiescence_polls{0};
    std::atomic<bool> signal_release{false};
};
static CallbackLoad callback_load;
struct Benchmark {
    esp_vision_runtime_t *runtime = nullptr;
    esp_vision_model_operations_t operations = {};
    Slot slots[4];
    StaticSemaphore_t entered_storage;
    SemaphoreHandle_t entered = nullptr;
    Invocation invocation, initialization;
    unsigned failures = 0, completions = 0, submitted = 0, continuous = 0;
    unsigned invalid_overlap = 0, valid_overlap = 0;
    std::atomic<unsigned> duplicate_release{0};
    esp_vision_request_id_t recent[16] = {};
    unsigned recent_next = 0;
    bool allow_cancel = false;
    std::atomic<unsigned> signal_operation{0};
    const Case *current = nullptr;
    native_tensor_spec spec = {};
    uint32_t model = 0;
    bool registered = false, loaded = false;
    bool fixed_rate_active = false;
};
static Benchmark b;
uint32_t now()
{
    return static_cast<uint32_t>(esp_timer_get_time());
}
void error(const char *operation, int status = -1)
{
    ++b.failures;
    printf("S0_EVENT {\"type\":\"error\",\"case\":\"%s\",\"operation\":\"%s\",\"status\":%d}\n",
           b.current ? b.current->name : "none", operation, status);
}
bool ok(esp_vision_run_status_t status, const char *operation)
{
    if (status == ESP_VISION_RUN_OK) {
        return true;
    }
    error(operation, status);
    return false;
}
Invocation &invocation(unsigned kind)
{
    return kind == 1 ? b.initialization : b.invocation;
}
void enter(unsigned kind)
{
    auto &call = invocation(kind);
    call.kind.store(kind);
    call.active.store(false);
    call.end.store(0);
    call.serial.fetch_add(1);
    if (kind == b.signal_operation.load()) {
        xSemaphoreGive(b.entered);
    }
    // The bracket starts after notification, immediately before delegation.
    // A caller preempting before this timestamp is not counted as overlap.
    call.begin.store(now());
    call.active.store(true);
}
void leave(unsigned kind)
{
    auto &call = invocation(kind);
    call.end.store(now());
    call.active.store(false);
}
esp_vision_run_status_t initialize(void *model, void *state, const esp_vision_input_t *input,
                                   const esp_vision_region_t *seed)
{
    enter(1);
    auto status = esp_vision_model_operations()->initialize(model, state, input, seed);
    leave(1);
    return status;
}
esp_vision_run_status_t run(void *model, void *state, const esp_vision_input_t *input,
                            const esp_vision_region_t *region,
                            const esp_vision_model_parameters_t *parameters, esp_vision_output_t *output)
{
    enter(2);
    auto status = esp_vision_model_operations()->run(model, state, input, region, parameters, output);
    leave(2);
    return status;
}
void release(void *context)
{
    auto *slot = static_cast<Slot *>(context);
    const unsigned delay_ms = callback_load.release_ms.load();
    if (delay_ms) {
        if (callback_load.signal_release.load()) {
            xSemaphoreGive(b.entered);
        }
        callback_load.release_begin.store(now());
        vTaskDelay(pdMS_TO_TICKS(delay_ms));
        callback_load.release_end.store(now());
        callback_load.releases.fetch_add(1);
    }
    slot->released.fetch_add(1);
    if (!slot->busy.exchange(false)) {
        b.duplicate_release.fetch_add(1);
    }
}
void consume(const esp_vision_runtime_completion_t *completion, void *)
{
    if (b.fixed_rate_active && completion->cookie && completion->cookie != &b) {
        auto *sample = static_cast<FixedSample *>(completion->cookie);
        sample->observed_us = now();
        sample->completed = true;
        sample->status = completion->status;
    }
    for (auto previous : b.recent) {
        if (previous && previous == completion->id) {
            error("duplicate_completion");
            return;
        }
    }
    b.recent[b.recent_next++ % 16] = completion->id;
    if (completion->cookie) {
        ++b.completions;
    } else {
        ++b.continuous;
    }
    if (completion->status == ESP_VISION_RUN_CANCELLED && b.allow_cancel) {
        return;
    }
    if (!ok(completion->status, "completion")) {
        return;
    }
    if (completion->call_count != 1 || completion->completed_stages != 1) {
        error("completion_stage_count");
        return;
    }
    const auto &call = completion->calls[0];
    if (!ok(call.status, "model_result") || call.output.truncated || call.output.bytes > call.output.capacity) {
        printf("S0_EVENT {\"type\":\"output_validation_failure\",\"case\":\"%s\",\"family\":%d,\"request_id\":%llu,\"job_status\":%d,\"status\":%d,\"kind\":%d,\"count\":%lu,\"bytes\":%zu,\"capacity\":%zu,\"truncated\":%s}\n",
               b.current ? b.current->name : "none", b.current ? static_cast<int>(b.current->family) : -1,
               static_cast<unsigned long long>(completion->id), static_cast<int>(completion->status), static_cast<int>(call.status), static_cast<int>(call.output.kind),
               static_cast<unsigned long>(call.output.count), call.output.bytes, call.output.capacity, call.output.truncated ? "true" : "false");
        error("output_bounds_or_truncated");
    }
}
void dispatch()
{
    while (esp_vision_runtime_dispatch(b.runtime, consume, nullptr)) {}
}
bool wait_completion(unsigned target, bool continuous = false)
{
    uint32_t start = now();
    while ((continuous ? b.continuous : b.completions) < target) {
        dispatch();
        if (now() - start > TIMEOUT_MS * 1000U) {
            error("completion_timeout");
            return false;
        }
        if ((continuous ? b.continuous : b.completions) < target) {
            vTaskDelay(1);
        }
    }
    return true;
}
bool ownership(const char *phase, int iteration)
{
    unsigned accepted = 0, released = 0;
    bool valid = b.duplicate_release.load() == 0;
    for (auto &slot : b.slots) {
        accepted += slot.accepted;
        released += slot.released.load();
        valid = valid && !slot.busy.load() && slot.accepted == slot.released.load();
    }
    printf("S0_EVENT {\"type\":\"ownership\",\"case\":\"%s\",\"phase\":\"%s\",\"iteration\":%d,\"accepted\":%u,\"released\":%u,\"duplicates\":%u,\"valid\":%s}\n",
           b.current->name, phase, iteration, accepted, released, b.duplicate_release.load(), valid ? "true" : "false");
    if (!valid) {
        error("input_exactly_once");
    }
    return valid;
}
bool input(esp_vision_input_t &out, uint32_t epoch)
{
    Slot *slot = nullptr;
    for (auto &candidate : b.slots) {
        bool available = false;
        if (candidate.busy.compare_exchange_strong(available, true)) {
            slot = &candidate;
            break;
        }
    }
    if (!slot) {
        error("input_slots_exhausted");
        return false;
    }
    out = {};
    out.data = slot->data;
    out.release = release;
    out.release_context = slot;
    out.source_epoch = epoch;
    out.timestamp_us = esp_timer_get_time();
    if (b.current->family == ESP_VISION_MODEL_TFLITE) {
        native_fill_tensor_zero(b.spec, slot->data);
        memcpy(slot->tensors, b.spec.views, sizeof(slot->tensors));
        out.kind = ESP_VISION_INPUT_TENSORS;
        out.tensors = slot->tensors;
        out.tensor_count = b.spec.count;
        out.bytes = b.spec.bytes;
    } else {
        out.kind = ESP_VISION_INPUT_RGB565;
        out.bytes = INPUT_BYTES;
        out.width = 160;
        out.height = 120;
        out.stride = 320;
        // Deterministic RGB565 gradients exercise the actual preprocessing path.
        auto *pixels = reinterpret_cast<uint16_t *>(slot->data);
        for (unsigned y = 0; y < 120; ++y) {
            for (unsigned x = 0; x < 160; ++x) {
                pixels[y * 160 + x] = ((x * 31 / 159) << 11) | ((y * 63 / 119) << 5) | ((x + y) % 32);
            }
        }
    }
    if (b.current->family == ESP_VISION_MODEL_NANOTRACK) {
        out.has_seed = true;
        out.seed = SEED;
    }
    return true;
}
bool submit_input(esp_vision_input_t &in, bool latest, uint32_t epoch)
{
    esp_vision_request_id_t id = 0;
    auto status = latest ? esp_vision_runtime_offer(b.runtime, epoch, &in)
                  : esp_vision_runtime_submit(b.runtime, &in, &b, &id);
    auto *slot = static_cast<Slot *>(in.release_context);
    if (status != ESP_VISION_RUN_OK) {
        slot->busy.store(false); // Rejection never transfers ownership.
        return ok(status, latest ? "offer" : "submit");
    }
    ++slot->accepted;
    if (!latest) {
        ++b.submitted;
    }
    return true;
}
bool admit(bool latest = false, uint32_t epoch = 0)
{
    esp_vision_input_t in;
    return input(in, latest ? epoch : 0) && submit_input(in, latest, epoch);
}
bool path(char *out, size_t capacity, const char *file)
{
    int count = snprintf(out, capacity, "%s/%s", CONFIG_NATIVE_ASSET_DIR, file);
    return count > 0 && static_cast<size_t>(count) < capacity;
}
bool load(int iteration, const char *phase = "load")
{
    esp_vision_model_config_t config;
    esp_vision_model_config_init(&config, b.current->family);
    for (int i = 0; i < 3; ++i) {
        if (b.current->files[i] && !path(config.paths[i], sizeof(config.paths[i]), b.current->files[i])) {
            error("model_path");
            return false;
        }
    }
    if (b.current->family == ESP_VISION_MODEL_OCR_REC && !path(config.dictionary, sizeof(config.dictionary), "charset.dat")) {
        error("dictionary_path");
        return false;
    }
    if (b.current->family == ESP_VISION_MODEL_TFLITE &&
            (!native_read_tensor_spec(config.paths[0], &b.spec) || b.spec.bytes > INPUT_BYTES)) {
        error("tensor_metadata");
        return false;
    }
    b.registered = ok(esp_vision_runtime_register_model(b.runtime, &b.operations, &config, sizeof(config), &b.model), "register");
    if (!b.registered) {
        return false;
    }
    if (!s0_phase_begin(phase, b.current->name, iteration)) {
        error("phase_begin");
        return false;
    }
    uint32_t begin = now();
    b.loaded = ok(esp_vision_runtime_load_model(b.runtime, b.model), "load");
    uint32_t elapsed = now() - begin;
    s0_phase_end();
    printf("S0_EVENT {\"type\":\"load\",\"case\":\"%s\",\"iteration\":%d,\"us\":%lu,\"valid\":%s}\n",
           b.current->name, iteration, static_cast<unsigned long>(elapsed), b.loaded ? "true" : "false");
    return b.loaded;
}
bool start(uint32_t *epoch, const esp_vision_runtime_source_t *custom_source = nullptr)
{
    esp_vision_runtime_plan_t plan = {};
    plan.stage_count = 1;
    plan.stages[0].model = b.model;
    plan.stages[0].input_stage = -1;
    plan.stages[0].max_targets = 1;
    plan.stages[0].output_bytes = b.current->family == ESP_VISION_MODEL_ESPDL ? 131072 : 4096;
    plan.stages[0].parameters = {.25f, .45f, 1};
    if (b.current->family == ESP_VISION_MODEL_OCR_DET) {
        // Request all detected regions. topk=1 intentionally marks additional
        // regions truncated, which is unsuitable for this full-output check.
        plan.stages[0].parameters.topk = 0;
        plan.stages[0].output_bytes = 131072;
    }
    esp_vision_runtime_source_t source = custom_source ? *custom_source : esp_vision_runtime_source_t{};
    esp_vision_runtime_binding_t binding = {};
    if (!ok(esp_vision_runtime_start(b.runtime, &source, &plan, &binding), "start")) {
        return false;
    }
    *epoch = binding.epoch;
    if (b.current->family == ESP_VISION_MODEL_NANOTRACK) {
        return ok(esp_vision_runtime_seed(b.runtime, binding.epoch, 0, &SEED), "seed");
    }
    return true;
}
bool stop()
{
    b.allow_cancel = true;
    bool valid = ok(esp_vision_runtime_stop(b.runtime), "stop");
    if (esp_vision_runtime_get_state(b.runtime) != ESP_VISION_RUNTIME_IDLE) {
        error("stop_state");
        valid = false;
    }
    dispatch();
    b.allow_cancel = false;
    return valid;
}
bool create()
{
    const esp_vision_runtime_config_t config = {2, 4, 2, 131072, 16384};
    if (!s0_phase_begin("create", b.current->name, 0)) {
        error("phase_begin");
        return false;
    }
    b.runtime = esp_vision_runtime_create(&config);
    s0_phase_end();
    b.submitted = b.completions = b.continuous = 0;
    b.recent_next = 0;
    memset(b.recent, 0, sizeof(b.recent));
    b.registered = b.loaded = false;
    if (!b.runtime) {
        error("create");
        return false;
    }
    return true;
}
bool destroy(int iteration)
{
    if (!b.runtime) {
        return true;
    }
    bool valid = true;
    if (esp_vision_runtime_get_state(b.runtime) == ESP_VISION_RUNTIME_RUNNING) {
        valid = stop();
    }
    if (b.loaded) {
        valid = ok(esp_vision_runtime_unload_model(b.runtime, b.model), "unload") && valid;
    }
    if (b.registered) {
        valid = ok(esp_vision_runtime_unregister_model(b.runtime, b.model), "unregister") && valid;
    }
    valid = ok(esp_vision_runtime_close(b.runtime), "close") && valid;
    b.allow_cancel = true;
    dispatch();
    b.allow_cancel = false;
    if (b.submitted != b.completions) {
        error("terminal_count");
        valid = false;
    }
    valid = ownership("destroy", iteration) && valid;
    if (!ok(esp_vision_runtime_destroy(b.runtime), "destroy")) {
        return false;
    }
    b.runtime = nullptr;
    b.loaded = b.registered = false;
    // Let FreeRTOS idle reclaim the deleted worker TCB/stack before the snapshot.
    vTaskDelay(2);
    s0_snapshot("destroyed", b.current->name, iteration);
    return valid;
}
struct Sample {
    uint32_t wall_us, backend_us;
    bool valid;
};
#if !CONFIG_NATIVE_S0_SUPPLEMENTAL_ONLY
static Sample samples[CONFIG_NATIVE_S0_SAMPLES];
#endif
bool inference(Sample *sample = nullptr, bool continuous = false, uint32_t epoch = 0)
{
    const unsigned before_failures = b.failures;
    const unsigned target = (continuous ? b.continuous : b.completions) + 1;
    const uint32_t begin = now();
    bool valid = admit(continuous, epoch) && wait_completion(target, continuous);
    const uint32_t elapsed = now() - begin;
    if (sample) {
        *sample = {elapsed, b.invocation.end.load() - b.invocation.begin.load(), valid && b.failures == before_failures};
    }
    return valid && b.failures == before_failures;
}
// A successful semaphore wait proves entry, not ongoing execution. Validity is
// determined from the actual backend interval after synchronous stop returns.
bool stop_sample(const char *scenario, int iteration, bool execute, bool queue, unsigned target_operation = 2)
{
    const unsigned initial_failures = b.failures;
    uint32_t epoch = 0;
    if (!start(&epoch)) {
        return false;
    }
    while (xSemaphoreTake(b.entered, 0) == pdTRUE) {}
    b.signal_operation.store(execute ? target_operation : 0);
    auto &call = invocation(target_operation);
    // The resource phase covers admission through stop; stop_us below covers
    // only the synchronous public stop API, excluding dispatch and metrics.
    bool phase_valid = s0_phase_begin(scenario, b.current->name, iteration);
    if (!phase_valid) {
        error("phase_begin");
    }
    bool valid = phase_valid;
    unsigned synchronization_wait_ticks = 0;
    uint32_t entry_notice_observed_us = 0, synchronization_wait_us = 0;
    // Prepare the two FIFO inputs and the latest frame before inference.
    // Synthesizing pixels after entry can outlast a short inference. Submit
    // only after entry so the first request is already outside the FIFO.
    esp_vision_input_t pending[3] = {};
    if (queue && valid) {
        valid = input(pending[0], 0) && input(pending[1], 0) && input(pending[2], epoch);
    }
    if (execute && valid) {
        valid = admit(b.current->family == ESP_VISION_MODEL_NANOTRACK && !queue, epoch);
        if (valid && xSemaphoreTake(b.entered, pdMS_TO_TICKS(TIMEOUT_MS)) != pdTRUE) {
            error("backend_entry_timeout");
            valid = false;
        }
        if (valid) {
            entry_notice_observed_us = now();
            if (target_operation == 1) {
                // Yield only the observer after the entry notification. The
                // actual initialization remains unmodified and may finish
                // before stop; such attempts still fail the overlap check.
                synchronization_wait_ticks = 1;
                vTaskDelay(1);
                synchronization_wait_us = now() - entry_notice_observed_us;
            }
        }
    }
    const uint32_t serial = call.serial.load();
    const unsigned operation = execute ? call.kind.load() : 0;
    if (queue) {
        for (unsigned i = 0; i < 3; ++i) {
            if (valid) {
                valid = submit_input(pending[i], i == 2, epoch);
            } else if (pending[i].release_context) {
                // Ownership of prepared but unsubmitted slots stays here.
                static_cast<Slot *>(pending[i].release_context)->busy.store(false);
            }
        }
    }
    const bool queue_admitted = !queue || valid;
    const bool active_at_stop = call.active.load();
    const uint32_t stop_begin = now();
    auto stop_status = esp_vision_runtime_stop(b.runtime);
    const uint32_t stop_end = now();
    if (phase_valid) {
        s0_phase_end();
    }
    b.signal_operation.store(0);
    valid = ok(stop_status, "stop") && valid;
    if (esp_vision_runtime_get_state(b.runtime) != ESP_VISION_RUNTIME_IDLE) {
        error("stop_state");
        valid = false;
    }
    b.allow_cancel = true;
    dispatch();
    b.allow_cancel = false;
    const uint32_t run_begin = execute ? call.begin.load() : 0;
    const uint32_t run_end = execute ? call.end.load() : 0;
    // A changed serial means the initial invocation ended before stop; do not
    // attribute another invocation's end timestamp to the entry notification.
    bool overlap = execute && active_at_stop && serial == call.serial.load() &&
                   stop_begin - run_begin < run_end - run_begin && run_end - run_begin < TIMEOUT_MS * 1000U;
    if (execute) {
        if (overlap) {
            ++b.valid_overlap;
        } else {
            ++b.invalid_overlap;
        }
    }
    valid = ownership(scenario, iteration) && valid && b.failures == initial_failures;
    printf("S0_EVENT {\"type\":\"stop\",\"case\":\"%s\",\"scenario\":\"%s\",\"iteration\":%d,\"clock\":\"uint32_us\",\"run_begin\":%lu,\"run_end\":%lu,\"operation\":%u,\"stop_begin\":%lu,\"stop_end\":%lu,\"stop_us\":%lu,\"entry_notice_observed_us\":%lu,\"synchronization_wait_ticks\":%u,\"synchronization_wait_us\":%lu,\"stop_request_offset_us\":%lu,\"active_at_stop\":%s,\"overlap\":%s,\"queue_admitted\":%s,\"valid\":%s}\n",
           b.current->name, scenario, iteration, static_cast<unsigned long>(run_begin), static_cast<unsigned long>(run_end), operation,
           static_cast<unsigned long>(stop_begin), static_cast<unsigned long>(stop_end), static_cast<unsigned long>(stop_end - stop_begin),
           static_cast<unsigned long>(entry_notice_observed_us), synchronization_wait_ticks, static_cast<unsigned long>(synchronization_wait_us),
           static_cast<unsigned long>(execute ? stop_begin - run_begin : 0), active_at_stop ? "true" : "false",
           overlap ? "true" : "false", queue_admitted ? "true" : "false", valid && (!execute || overlap) ? "true" : "false");
    return valid;
}
bool fixed_rate(uint32_t epoch)
{
    const unsigned initial_failures = b.failures;
    (void)epoch; // One-shot jobs preserve every admitted frame, including tracking seeds.
    constexpr uint32_t period_us = 1000000U / CONFIG_NATIVE_S0_FIXED_RATE_HZ;
    for (auto &sample : fixed_samples) {
        sample = {};
    }
    if (!s0_phase_begin("fixed_rate", b.current->name, 0)) {
        error("phase_begin");
        return false;
    }
    b.fixed_rate_active = true;
    const uint32_t base = now();
    unsigned offered = 0, accepted = 0;
    const unsigned terminal_before = b.completions;
    bool valid = true;
    while (offered < CONFIG_NATIVE_S0_FIXED_RATE_FRAMES) {
        dispatch();
        const uint32_t elapsed = now() - base;
        if (elapsed >= offered * period_us) {
            auto &sample = fixed_samples[offered];
            sample.arrival_us = base + offered * period_us;
            sample.admission_us = now();
            bool free_slot = false;
            for (auto &slot : b.slots) {
                free_slot = free_slot || !slot.busy.load();
            }
            sample.status = ESP_VISION_RUN_BUSY;
            if (free_slot) {
                esp_vision_input_t in;
                if (!input(in, 0)) {
                    valid = false;
                    break;
                }
                sample.admission_us = now();
                auto status = esp_vision_runtime_submit(b.runtime, &in, &sample, &sample.id);
                auto *slot = static_cast<Slot *>(in.release_context);
                sample.status = status;
                if (status == ESP_VISION_RUN_OK) {
                    ++slot->accepted;
                    ++b.submitted;
                    ++accepted;
                    sample.accepted = true;
                } else {
                    slot->busy.store(false);
                    if (status != ESP_VISION_RUN_BUSY) {
                        ok(status, "fixed_rate_admission");
                        valid = false;
                    }
                }
            }
            ++offered;
        }
        // One-tick observation resolution; arrival times remain anchored to base.
        vTaskDelay(1);
    }
    // Include the complete last period, not a shortened final sample interval.
    while (now() - base < CONFIG_NATIVE_S0_FIXED_RATE_FRAMES * period_us) {
        dispatch();
        vTaskDelay(1);
    }
    // Snapshot output follows the CPU window; already-admitted unfinished frames
    // have missed the final deadline. Later observation cannot turn a pass into a miss.
    dispatch();
    s0_phase_end();
    valid = wait_completion(terminal_before + accepted) && valid;
    b.fixed_rate_active = false;
    unsigned missed = 0, rejected = 0;
    for (unsigned i = 0; i < offered; ++i) {
        const auto &sample = fixed_samples[i];
        const bool deadline_miss = !sample.accepted || !sample.completed || sample.observed_us - sample.arrival_us > period_us;
        missed += deadline_miss;
        rejected += !sample.accepted;
        printf("S0_EVENT {\"type\":\"fixed_rate_frame\",\"case\":\"%s\",\"iteration\":%u,\"clock\":\"uint32_us\",\"arrival_us\":%lu,\"admission_us\":%lu,\"observed_us\":%lu,\"period_us\":%lu,\"admission_late_us\":%lu,\"completion_observed_latency_us\":%lu,\"accepted\":%s,\"completed\":%s,\"status\":%d,\"deadline_miss\":%s}\n",
               b.current->name, i, static_cast<unsigned long>(sample.arrival_us), static_cast<unsigned long>(sample.admission_us), static_cast<unsigned long>(sample.observed_us),
               static_cast<unsigned long>(period_us), static_cast<unsigned long>(sample.admission_us - sample.arrival_us),
               static_cast<unsigned long>(sample.completed ? sample.observed_us - sample.arrival_us : 0), sample.accepted ? "true" : "false", sample.completed ? "true" : "false", sample.status, deadline_miss ? "true" : "false");
    }
    valid = valid && b.failures == initial_failures;
    printf("S0_EVENT {\"type\":\"fixed_rate_summary\",\"case\":\"%s\",\"clock\":\"uint32_us\",\"base_us\":%lu,\"period_us\":%lu,\"offered\":%u,\"accepted\":%u,\"rejected\":%u,\"deadline_misses\":%u,\"poll_tick_ms\":%u,\"input_mode\":\"oneshot_seeded_for_track\",\"arrival\":\"absolute_periodic\",\"valid\":%s}\n",
           b.current->name, static_cast<unsigned long>(base), static_cast<unsigned long>(period_us), offered, accepted, rejected, missed, static_cast<unsigned>(portTICK_PERIOD_MS), valid ? "true" : "false");
    return valid;
}
esp_vision_run_status_t callback_source_start(void *, uint32_t)
{
    callback_load.starts.fetch_add(1);
    return ESP_VISION_RUN_OK;
}
void callback_source_stop(void *)
{
    callback_load.stop_begin.store(now());
    if (callback_load.stop_ms.load()) {
        vTaskDelay(pdMS_TO_TICKS(callback_load.stop_ms.load()));
    }
    callback_load.stop_end.store(now());
    callback_load.tail_start.store(now());
    callback_load.stops.fetch_add(1);
}
bool callback_source_quiescent(void *)
{
    callback_load.quiescence_polls.fetch_add(1);
    return now() - callback_load.tail_start.load() >= callback_load.tail_ms.load() * 1000U;
}
bool callback_samples()
{
    const esp_vision_runtime_source_t source = {callback_source_start, callback_source_stop, callback_source_quiescent, nullptr};
    const char *names[] = {"callback_input_release", "callback_source_stop", "callback_source_quiescent"};
    bool valid = true;
    for (unsigned mode = 0; valid && mode < 3; ++mode) {
        for (int i = 0; valid && i < CONFIG_NATIVE_S0_CALLBACK_SAMPLES; ++i) {
            const unsigned initial_failures = b.failures;
            callback_load.release_ms.store(mode == 0 ? 20 : 0);
            callback_load.stop_ms.store(mode == 1 ? 30 : 0);
            callback_load.tail_ms.store(mode == 2 ? 40 : 0);
            callback_load.release_begin.store(0);
            callback_load.release_end.store(0);
            callback_load.releases.store(0);
            callback_load.starts.store(0);
            callback_load.stops.store(0);
            callback_load.quiescence_polls.store(0);
            callback_load.signal_release.store(mode == 0);
            b.signal_operation.store(0);
            while (xSemaphoreTake(b.entered, 0) == pdTRUE) {}
            uint32_t epoch = 0;
            if (!start(&epoch, &source)) {
                valid = false;
                break;
            }
            bool phase = s0_phase_begin(names[mode], b.current->name, i);
            if (!phase) {
                error("phase_begin");
                valid = false;
            }
            if (valid && mode == 0) {
                valid = admit();
                if (valid && xSemaphoreTake(b.entered, pdMS_TO_TICKS(TIMEOUT_MS)) != pdTRUE) {
                    error("release_entry_timeout");
                    valid = false;
                }
            }
            const uint32_t begin = now();
            auto status = esp_vision_runtime_stop(b.runtime);
            const uint32_t end = now();
            if (phase) {
                s0_phase_end();
            }
            valid = ok(status, "callback_stop") && valid;
            if (esp_vision_runtime_get_state(b.runtime) != ESP_VISION_RUNTIME_IDLE) {
                error("callback_stop_state");
                valid = false;
            }
            b.allow_cancel = true;
            dispatch();
            b.allow_cancel = false;
            const uint32_t release_begin = callback_load.release_begin.load();
            const uint32_t release_end = callback_load.release_end.load();
            bool release_overlap = mode != 0 || (begin - release_begin < release_end - release_begin);
            if (mode == 0) {
                if (release_overlap) {
                    ++b.valid_overlap;
                } else {
                    ++b.invalid_overlap;
                }
            }
            bool callbacks_valid = callback_load.starts.load() == 1 && callback_load.stops.load() == 1 && callback_load.quiescence_polls.load() > 0 &&
                                   (mode != 0 || callback_load.releases.load() == 1);
            if (!callbacks_valid) {
                error("callback_counts");
                valid = false;
            }
            valid = ownership(names[mode], i) && valid && b.failures == initial_failures;
            printf("S0_EVENT {\"type\":\"callback_load\",\"case\":\"%s\",\"scenario\":\"%s\",\"iteration\":%d,\"artificial_callback_load\":true,\"delay_semantics\":\"requested_ms_converted_to_ticks_use_measured_intervals\",\"release_delay_ms\":%u,\"source_stop_delay_ms\":%u,\"quiescent_tail_ms\":%u,\"clock\":\"uint32_us\",\"stop_begin\":%lu,\"stop_end\":%lu,\"stop_us\":%lu,\"release_begin\":%lu,\"release_end\":%lu,\"source_stop_begin\":%lu,\"source_stop_end\":%lu,\"tail_start\":%lu,\"source_start_calls\":%u,\"source_stop_calls\":%u,\"delayed_release_calls\":%u,\"quiescence_polls\":%u,\"release_overlap\":%s,\"idle\":%s,\"valid\":%s}\n",
                   b.current->name, names[mode], i, callback_load.release_ms.load(), callback_load.stop_ms.load(), callback_load.tail_ms.load(),
                   static_cast<unsigned long>(begin), static_cast<unsigned long>(end), static_cast<unsigned long>(end - begin),
                   static_cast<unsigned long>(release_begin), static_cast<unsigned long>(release_end), static_cast<unsigned long>(callback_load.stop_begin.load()), static_cast<unsigned long>(callback_load.stop_end.load()), static_cast<unsigned long>(callback_load.tail_start.load()),
                   callback_load.starts.load(), callback_load.stops.load(), callback_load.releases.load(), callback_load.quiescence_polls.load(), release_overlap ? "true" : "false", esp_vision_runtime_get_state(b.runtime) == ESP_VISION_RUNTIME_IDLE ? "true" : "false", valid && release_overlap ? "true" : "false");
        }
    }
    callback_load.release_ms.store(0);
    callback_load.stop_ms.store(0);
    callback_load.tail_ms.store(0);
    callback_load.signal_release.store(false);
    return valid;
}
bool selection_valid()
{
    const char *cursor = CONFIG_NATIVE_CASES;
    while (*cursor) {
        const char *end = strchr(cursor, ',');
        size_t length = end ? static_cast<size_t>(end - cursor) : strlen(cursor);
        bool known = false;
        for (const auto &c : CASES) {
            if (strlen(c.name) == length && !strncmp(cursor, c.name, length)) {
                known = true;
                break;
            }
        }
        if (!known || (end && !end[1])) {
            error("invalid_case_selection");
            return false;
        }
        if (!end) {
            break;
        }
        cursor = end + 1;
    }
    return true;
}
bool selected(const char *name)
{
    const char *cursor = CONFIG_NATIVE_CASES;
    if (!*cursor) {
        return true;
    }
    while (*cursor) {
        const char *end = strchr(cursor, ',');
        size_t length = end ? static_cast<size_t>(end - cursor) : strlen(cursor);
        if (strlen(name) == length && !strncmp(cursor, name, length)) {
            return true;
        }
        if (!end) {
            break;
        }
        cursor = end + 1;
    }
    return false;
}
const Case *find_case(const char *name)
{
    for (const auto &c : CASES) {
        if (!strcmp(c.name, name)) {
            return &c;
        }
    }
    return nullptr;
}
struct Resident {
    const Case *c = nullptr;
    uint32_t model = 0;
    native_tensor_spec spec = {};
    bool registered = false, loaded = false;
};
Resident resident()
{
    return {b.current, b.model, b.spec, b.registered, b.loaded};
}
void activate(const Resident &r)
{
    b.current = r.c;
    b.model = r.model;
    b.spec = r.spec;
    b.registered = r.registered;
    b.loaded = r.loaded;
}
bool switch_to(const Resident &next, const char *pair, int iteration)
{
    const char *previous = b.current->name;
    const uint32_t stop_begin = now();
    auto status = esp_vision_runtime_stop(b.runtime);
    const uint32_t stop_end = now();
    bool valid = ok(status, "switch_stop");
    b.allow_cancel = true;
    dispatch();
    b.allow_cancel = false;
    if (esp_vision_runtime_get_state(b.runtime) != ESP_VISION_RUNTIME_IDLE) {
        error("switch_idle");
        valid = false;
    }
    valid = ownership("switch_stop", iteration) && valid;
    activate(next);
    uint32_t epoch = 0;
    const uint32_t start_begin = now();
    valid = start(&epoch) && valid;
    const uint32_t start_end = now();
    if (valid) {
        valid = inference();
    }
    printf("S0_EVENT {\"type\":\"model_switch\",\"pair\":\"%s\",\"iteration\":%d,\"from\":\"%s\",\"to\":\"%s\",\"both_resident\":true,\"clock\":\"uint32_us\",\"stop_begin\":%lu,\"stop_end\":%lu,\"start_begin\":%lu,\"start_end\":%lu,\"stop_us\":%lu,\"start_us\":%lu,\"valid\":%s}\n",
           pair, iteration, previous, next.c->name, static_cast<unsigned long>(stop_begin), static_cast<unsigned long>(stop_end), static_cast<unsigned long>(start_begin), static_cast<unsigned long>(start_end), static_cast<unsigned long>(stop_end - stop_begin), static_cast<unsigned long>(start_end - start_begin), valid ? "true" : "false");
    return valid;
}
bool dual_resident_pair(const char *first_name, const char *second_name, const char *label)
{
    if (!selected(first_name) || !selected(second_name)) {
        return true;
    }
    b.current = find_case(first_name);
    if (!create()) {
        return false;
    }
    bool valid = load(0, "dual_resident_load_first");
    const Resident first = resident();
    b.current = find_case(second_name);
    b.model = 0;
    b.registered = b.loaded = false;
    b.spec = {};
    if (valid) {
        valid = load(0, "dual_resident_load_second");
    }
    const Resident second = resident();
    s0_snapshot("dual_resident_loaded", label, 0);
    if (valid) {
        activate(first);
        uint32_t epoch = 0;
        valid = start(&epoch) && inference();
        for (int i = 0; valid && i < CONFIG_NATIVE_S0_SWITCH_ROUNDS; ++i) {
            bool phase = s0_phase_begin("dual_resident_switch", label, i);
            if (!phase) {
                error("phase_begin");
                valid = false;
                break;
            }
            valid = switch_to(second, label, i) && switch_to(first, label, i);
            s0_phase_end();
        }
    }
    if (esp_vision_runtime_get_state(b.runtime) == ESP_VISION_RUNTIME_RUNNING) {
        valid = stop() && valid;
    }
    const Resident *residents[] = {&second, &first};
    for (const auto *r : residents) {
        if (r->loaded) {
            valid = ok(esp_vision_runtime_unload_model(b.runtime, r->model), "dual_unload") && valid;
        }
        if (r->registered) {
            valid = ok(esp_vision_runtime_unregister_model(b.runtime, r->model), "dual_unregister") && valid;
        }
    }
    b.loaded = b.registered = false;
    valid = destroy(0) && valid;
    return valid;
}
bool measure_case(const Case &c, bool with_callbacks)
{
    b.current = &c;
    s0_snapshot("case_baseline", c.name, 0);
    if (!create() || !load(-1)) {
        destroy(-1);
        return false;
    }
    bool valid = true;
    uint32_t epoch = 0;
#if !CONFIG_NATIVE_S0_SUPPLEMENTAL_ONLY
    bool idle_phase = s0_phase_begin("idle_cpu", c.name, 0);
    if (!idle_phase) {
        error("phase_begin");
        destroy(-1);
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(2000));
    s0_phase_end();
    valid = start(&epoch);
    const bool tracking = c.family == ESP_VISION_MODEL_NANOTRACK;
    for (int i = 0; valid && i < CONFIG_NATIVE_S0_WARMUP; ++i) {
        valid = inference(nullptr, tracking, epoch);
    }
    s0_tasks_snapshot("warmup_complete", c.name, 0);
    const char *steady_phase_name = tracking ? "steady_tracking_continuous" : "steady_inference";
    bool steady_phase = valid && s0_phase_begin(steady_phase_name, c.name, 0);
    if (valid && !steady_phase) {
        error("phase_begin");
        valid = false;
    }
    int measured = 0;
    for (; valid && measured < CONFIG_NATIVE_S0_SAMPLES; ++measured) {
        valid = inference(&samples[measured], tracking, epoch);
    }
    if (steady_phase) {
        s0_phase_end();
    }
    for (int i = 0; i < measured; ++i) {
        printf("S0_EVENT {\"type\":\"inference\",\"case\":\"%s\",\"iteration\":%d,\"wall_us\":%lu,\"backend_us\":%lu,\"valid\":%s}\n",
               c.name, i, static_cast<unsigned long>(samples[i].wall_us), static_cast<unsigned long>(samples[i].backend_us), samples[i].valid ? "true" : "false");
    }
    valid = stop() && valid;
    for (int i = 0; valid && i < CONFIG_NATIVE_S0_STOP_SAMPLES; ++i) {
        valid = stop_sample("stop_idle", i, false, false) &&
                stop_sample(c.family == ESP_VISION_MODEL_NANOTRACK ? "stop_tracking" : "stop_executing", i, true, false) &&
                stop_sample("stop_queue_latest", i, true, true);
    }
#endif
    if (valid) {
        valid = start(&epoch);
        // Warm the same one-shot path used by the periodic load, outside its CPU window.
        for (int i = 0; valid && i < CONFIG_NATIVE_S0_WARMUP; ++i) {
            valid = inference();
        }
        if (valid) {
            valid = fixed_rate(epoch);
        }
        valid = stop() && valid;
    }
    if (valid && c.family == ESP_VISION_MODEL_NANOTRACK) {
        for (int i = 0; valid && i < CONFIG_NATIVE_S0_STOP_SAMPLES; ++i) {
            valid = stop_sample("stop_initialize", i, true, false, 1);
        }
    }
    if (valid && with_callbacks) {
        valid = callback_samples();
    }
    valid = destroy(-1) && valid;
#if !CONFIG_NATIVE_S0_SUPPLEMENTAL_ONLY
    for (int i = 0; valid && i < CONFIG_NATIVE_S0_CYCLES; ++i) {
        s0_snapshot("cycle_before", c.name, i);
        valid = create() && load(i) && start(&epoch) && inference();
        valid = destroy(i) && valid;
    }
#endif
    return valid;
}
} // namespace

extern "C" void s0_benchmark_run(void)
{
    s0_metrics_init();
    printf("S0_EVENT {\"type\":\"configuration\",\"warmup\":%d,\"samples\":%d,\"cycles\":%d,\"stop_samples\":%d,\"input_slots\":4,\"input_bytes\":38400,\"queue_depth\":2,\"completion_count\":4,\"result_bytes\":131072,\"max_calls\":2,\"state_bytes\":16384,\"stimulus\":\"synthetic_not_accuracy\",\"arrival\":\"scenario_specific\",\"timing_boundary\":\"delegation_bracket\"}\n",
           CONFIG_NATIVE_S0_WARMUP, CONFIG_NATIVE_S0_SAMPLES, CONFIG_NATIVE_S0_CYCLES, CONFIG_NATIVE_S0_STOP_SAMPLES);
    printf("S0_EVENT {\"type\":\"supplemental_configuration\",\"fixed_rate_hz\":%d,\"fixed_rate_frames\":%d,\"switch_rounds\":%d,\"callback_samples\":%d}\n",
           CONFIG_NATIVE_S0_FIXED_RATE_HZ, CONFIG_NATIVE_S0_FIXED_RATE_FRAMES, CONFIG_NATIVE_S0_SWITCH_ROUNDS, CONFIG_NATIVE_S0_CALLBACK_SAMPLES);
    b.operations = *esp_vision_model_operations();
    if (b.operations.initialize) {
        b.operations.initialize = initialize;
    }
    b.operations.run = run;
    b.entered = xSemaphoreCreateBinaryStatic(&b.entered_storage);
    bool ready = b.entered && native_rom_vfs_register() == ESP_OK && selection_valid();
    for (auto &slot : b.slots) {
        slot.data = static_cast<uint8_t *>(heap_caps_malloc(INPUT_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        ready = ready && slot.data;
    }
    if (!ready) {
        error("harness_setup");
    }
    unsigned case_count = 0;
    if (ready) {
        s0_trace_begin();
        for (const auto &c : CASES) {
            if (selected(c.name)) {
                ++case_count;
                if (!measure_case(c, case_count == 1)) {
                    break;
                }
            }
        }
        if (!case_count) {
            error("no_selected_case");
        }
        if (!b.failures && !b.runtime) {
            bool pairs_ok = dual_resident_pair("face", "pedestrian", "face_pedestrian") &&
                            dual_resident_pair("sine", "person", "sine_person") &&
                            dual_resident_pair("face", "sine", "face_sine");
            if (!pairs_ok && !b.failures) {
                error("dual_resident_pairs");
            }
        }
        s0_trace_end();
    }
    // A failed destroy retains ownership; never free live borrowed storage.
    if (!b.runtime) {
        for (auto &slot : b.slots) {
            heap_caps_free(slot.data);
            slot.data = nullptr;
        }
        native_rom_vfs_unregister();
        if (b.entered) {
            vSemaphoreDelete(b.entered);
        }
    }
    s0_snapshot("benchmark_end", "all", 0);
    printf("S0_DONE {\"failures\":%u,\"cases\":%u,\"valid_overlap\":%u,\"invalid_overlap\":%u,\"resources_retained\":%s,\"status\":\"%s\"}\n",
           b.failures, case_count, b.valid_overlap, b.invalid_overlap, b.runtime ? "true" : "false",
           b.failures ? "FAIL" : (b.invalid_overlap ? "INCOMPLETE" : "PASS"));
}
