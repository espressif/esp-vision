/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_runtime.h"
#include "vision_models.h"
#include "rom_vfs.h"
#include "native_console.h"
#include "tensor_metadata.h"
#include "sdkconfig.h"
#ifdef CONFIG_NATIVE_S0_BENCHMARK
#include "s0_benchmark.h"
#include "s0_test_control.h"
#endif
#include "elf_identity.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <cstdlib>
#include <initializer_list>
#include <sys/stat.h>

static constexpr size_t INPUT_BYTES = 160 * 120 * 2;
static constexpr int64_t TIMEOUT_US = 30000000;
static constexpr esp_vision_region_t SEED = {.25f, .25f, .5f, .5f};
struct Case {
    const char *name;
    esp_vision_model_family_t family;
    const char *files[3];
};
static const Case cases[] = {
    {"face", ESP_VISION_MODEL_ESPDET, {"face.espdl"}},
    {"cat", ESP_VISION_MODEL_ESPDET, {"cat.espdl"}},
    {"cat_dog", ESP_VISION_MODEL_ESPDET, {"cat_dog.espdl"}},
    {"dog", ESP_VISION_MODEL_ESPDET, {"dog.espdl"}},
    {"hand", ESP_VISION_MODEL_ESPDET, {"hand.espdl"}},
    {"hardhat", ESP_VISION_MODEL_ESPDET, {"hardhat.espdl"}},
    {"pedestrian", ESP_VISION_MODEL_PEDESTRIAN, {"pedestrian.espdl"}},
    {"yolo", ESP_VISION_MODEL_YOLO11, {"yolo.espdl"}},
    {"pose", ESP_VISION_MODEL_POSE, {"pose.espdl"}},
    {"raw", ESP_VISION_MODEL_ESPDL, {"yolo.espdl"}},
    {"track", ESP_VISION_MODEL_NANOTRACK, {"template.espdl", "search.espdl", "head.espdl"}},
    {"ocr_det", ESP_VISION_MODEL_OCR_DET, {"ocr_det.espdl"}},
    {"ocr_rec", ESP_VISION_MODEL_OCR_REC, {"ocr_rec.espdl"}},
    {"sine", ESP_VISION_MODEL_TFLITE, {"sine.tflite"}},
    {"person", ESP_VISION_MODEL_TFLITE, {"person.tflite"}},
    {"imagenet", ESP_VISION_MODEL_IMAGENET, {"imagenet_cls_mobilenetv2_s8_v1.espdl"}},
};
static constexpr size_t CASE_COUNT = sizeof(cases) / sizeof(cases[0]);
struct InputSlot {
    std::atomic<bool> busy{false};
    uint8_t *data = nullptr;
    esp_vision_tensor_view_t tensors[8];
};
struct Event {
    esp_vision_request_id_t id;
    esp_vision_run_status_t status;
    uint32_t epoch, needs_init;
    void *cookie;
};
struct Demo {
    esp_vision_runtime_t *runtime = nullptr;
    InputSlot inputs[4];
    Event events[8];
    size_t event_count = 0;
    esp_vision_request_id_t recent[16] = {};
    size_t recent_next = 0;
    std::atomic<unsigned> releases{0};
    unsigned accepted = 0;
    uint32_t continuous = 0, last_epoch = 0;
    size_t expected_calls = 1;
    bool failed = false;
    bool closing = false;
};
static Demo demo; /* Live until close, including error drains. */
static bool check(esp_vision_run_status_t status, const char *where)
{
    if (status == ESP_VISION_RUN_OK) {
        return true;
    }
    printf("FAIL operation=%s status=%d\n", where, (int)status);
    demo.failed = true;
    return false;
}
static bool fail(const char *where)
{
    printf("FAIL operation=%s\n", where);
    demo.failed = true;
    return false;
}
static bool path(char *out, size_t size, const char *name)
{
    int n = snprintf(out, size, "%s/%s", CONFIG_NATIVE_ASSET_DIR, name);
    return n > 0 && (size_t)n < size;
}
static bool selected(const char *name)
{
    const char *p = CONFIG_NATIVE_CASES;
    if (!*p) {
        return true;
    }
    while (*p) {
        const char *end = strchr(p, ',');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        if (strlen(name) == n && !strncmp(p, name, n)) {
            return true;
        }
        if (!end) {
            break;
        }
        p = end + 1;
    }
    return false;
}
static bool validate_selection(void)
{
    const char *p = CONFIG_NATIVE_CASES;
    while (*p) {
        const char *end = strchr(p, ',');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        bool known = false;
        for (const auto &c : cases)if (strlen(c.name) == n && !strncmp(p, c.name, n)) {
                known = true;
            }
        if (!known) {
            return fail("unknown/empty case name (no spaces allowed)");
        }
        if (!end) {
            break;
        }
        p = end + 1;
        if (!*p) {
            return fail("empty trailing case");
        }
    }
    return true;
}
static bool available(const Case &c, bool *missing)
{
    *missing = false;
    char name[256];
    for (int i = 0; i < 4; ++i) {
        const char *file = i < 3 ? c.files[i] : (c.family == ESP_VISION_MODEL_OCR_REC ? "charset.dat" : nullptr);
        if (!file) {
            continue;
        }
        if (!path(name, sizeof(name), file)) {
            return fail("asset path too long");
        }
        struct stat st = {};
        if (stat(name, &st)) {
            if (errno == ENOENT) {
                printf("SKIP case=%s missing=%s\n", c.name, name);
                *missing = true;
            } else {
                return fail("asset stat I/O error");
            }
        } else if (!S_ISREG(st.st_mode) || st.st_size <= 0) {
            return fail("empty/non-file asset");
        }
    }
    return true;
}
static void release_input(void *context)
{
    auto slot = (InputSlot*)context;
    demo.releases.fetch_add(1);
    slot->busy.store(false);
}
static bool input_for(const native_tensor_spec *spec, bool tracking, uint32_t epoch, esp_vision_input_t *input)
{
    InputSlot *slot = nullptr;
    for (auto &candidate : demo.inputs) {
        bool free = false;
        if (candidate.busy.compare_exchange_strong(free, true)) {
            slot = &candidate;
            break;
        }
    }
    if (!slot) {
        return fail("input pool exhausted");
    }
    *input = {};
    input->data = slot->data;
    input->timestamp_us = esp_timer_get_time();
    input->source_epoch = epoch;
    input->release = release_input;
    input->release_context = slot;
    if (spec) {
        native_fill_tensor_zero(*spec, slot->data);
        memcpy(slot->tensors, spec->views, sizeof(slot->tensors));
        input->bytes = spec->bytes;
        input->kind = ESP_VISION_INPUT_TENSORS;
        input->tensors = slot->tensors;
        input->tensor_count = spec->count;
    } else {
        /* Synthetic gradients exercise preprocessing; not an accuracy target. */
        auto pixels = (uint16_t*)slot->data;
        for (unsigned y = 0; y < 120; ++y)for (unsigned x = 0; x < 160; ++x) {
                pixels[y * 160 + x] = ((x * 31 / 159) << 11) | ((y * 63 / 119) << 5) | ((x + y) % 32);
            }
        input->bytes = INPUT_BYTES;
        input->kind = ESP_VISION_INPUT_RGB565;
        input->width = 160;
        input->height = 120;
        input->stride = 320;
    }
    if (tracking) {
        input->has_seed = true;
        input->seed = SEED;
    }
    return true;
}
static void discard_unaccepted(esp_vision_input_t &input)
{
    ((InputSlot*)input.release_context)->busy.store(false);
}
static void consume(const esp_vision_runtime_completion_t *c, void*)
{
    for (auto id : demo.recent)if (id == c->id) {
            fail("duplicate terminal callback");
            return;
        }
    demo.recent[demo.recent_next++ % 16] = c->id;
    if (c->status != ESP_VISION_RUN_OK) {
        if (c->status != ESP_VISION_RUN_CANCELLED || !demo.closing) {
            check(c->status, "job");
        }
    } else if (c->call_count != demo.expected_calls ||
               c->completed_stages != (1u << demo.expected_calls) - 1u) {
        fail("job stage count");
    } else {
        for (size_t i = 0; i < c->call_count; ++i) {
            if (c->calls[i].status != ESP_VISION_RUN_OK || c->calls[i].output.truncated) {
                printf("STAGE_ERROR stage=%u status=%d kind=%d count=%lu bytes=%u capacity=%u truncated=%d\n",
                       (unsigned)c->calls[i].stage, (int)c->calls[i].status,
                       (int)c->calls[i].output.kind, (unsigned long)c->calls[i].output.count,
                       (unsigned)c->calls[i].output.bytes, (unsigned)c->calls[i].output.capacity,
                       c->calls[i].output.truncated);
                fail("failed/truncated stage output");
            }
        }
        const auto &call = c->calls[0];
        const auto &o = call.output;
        if (call.status != ESP_VISION_RUN_OK || o.truncated) {
            fail("failed/truncated output");
        } else {
            printf("RESULT id=%llu kind=%d count=%lu bytes=%u epoch=%lu", (unsigned long long)c->id, (int)o.kind, (unsigned long)o.count, (unsigned)o.bytes, (unsigned long)c->epoch);
            if ((o.kind == ESP_VISION_RESULT_DETECTIONS || o.kind == ESP_VISION_RESULT_TEXT_REGIONS) && o.count && o.bytes >= sizeof(esp_vision_detection_t)) {
                const auto &d = *(const esp_vision_detection_t*)o.data;
                printf(" first=(%.3f,%.3f,%.3f,%.3f score=%.3f category=%ld)", d.region.x, d.region.y, d.region.width, d.region.height, d.score, (long)d.category);
            }
            if (o.kind == ESP_VISION_RESULT_TENSORS) {
                if (!o.count || o.count > o.bytes / sizeof(esp_vision_tensor_view_t)) {
                    fail("tensor descriptors");
                } else for (size_t i = 0; i < o.count; ++i) {
                        const auto &t = ((const esp_vision_tensor_view_t*)o.data)[i];
                        if (!t.bytes || t.offset > o.bytes || t.bytes > o.bytes - t.offset) {
                            fail("tensor output bounds");
                            break;
                        }
                        printf(" tensor%u=%c:%lu", (unsigned)i, t.dtype, (unsigned long)t.bytes);
                        if (t.dtype == 'f' && t.bytes >= sizeof(float)) {
                            float v;
                            memcpy(&v, o.data + t.offset, sizeof(v));
                            printf(":%.5f", v);
                        }
                    }
            }
            putchar('\n');
        }
    }
    if (c->origin == ESP_VISION_COMPLETION_OFFER) {
        ++demo.continuous;
        demo.last_epoch = c->epoch;
        return;
    }
    if (demo.event_count == 8) {
        fail("event slots exhausted");
        return;
    }
    demo.events[demo.event_count++] = {c->id, c->status, c->epoch, c->needs_init, c->cookie};
}
static void poll(void)
{
    while (esp_vision_runtime_dispatch(demo.runtime, consume, nullptr)) {};
}
static bool wait(esp_vision_request_id_t id, Event *event = nullptr, bool closing = false)
{
    int64_t deadline = esp_timer_get_time() + TIMEOUT_US;
    for (;;) {
        poll();
        for (size_t i = 0; i < demo.event_count; ++i)if (demo.events[i].id == id) {
                Event e = demo.events[i];
                demo.events[i] = demo.events[--demo.event_count];
                if (event) {
                    *event = e;
                }
                return check(e.status, "terminal") && (closing || !demo.failed);
            }
        if (esp_timer_get_time() > deadline) {
            fail("completion timeout");
            if (!closing) {
                return false;
            }
            printf("CLOSE still draining; storage/input ownership retained\n");
            deadline = esp_timer_get_time() + TIMEOUT_US;
        }
        vTaskDelay(1);
    }
}
static esp_vision_runtime_plan_t plan_for(uint32_t id, esp_vision_model_family_t family)
{
    esp_vision_runtime_plan_t p = {};
    p.stage_count = 1;
    auto &s = p.stages[0];
    s.model = id;
    s.input_stage = -1;
    s.max_targets = 1;
    s.output_bytes = family == ESP_VISION_MODEL_ESPDL ? 131072 : 4096;
    // OCR reports a dropped region when top-1 deliberately excludes further
    // detections. Exercise all regions within this slot, keeping strict failure
    // on real capacity truncation instead of weakening the acceptance check.
    s.parameters = {.25f, .45f, family == ESP_VISION_MODEL_OCR_DET ? 0u : 1u};
    return p;
}
static bool load(const Case &c, uint32_t *id, native_tensor_spec *spec)
{
    esp_vision_model_config_t cfg;
    esp_vision_model_config_init(&cfg, c.family);
    for (int i = 0; i < 3; ++i)if (c.files[i] && !path(cfg.paths[i], sizeof(cfg.paths[i]), c.files[i])) {
            return fail("model path too long");
        }
    if (c.family == ESP_VISION_MODEL_OCR_REC && !path(cfg.dictionary, sizeof(cfg.dictionary), "charset.dat")) {
        return fail("dictionary path too long");
    }
    if (c.family == ESP_VISION_MODEL_TFLITE && !native_read_tensor_spec(cfg.paths[0], spec)) {
        return fail("TFLite metadata");
    }
    if (!check(esp_vision_runtime_register_model(demo.runtime, esp_vision_model_operations(), &cfg, sizeof(cfg), id), "register")) {
        return false;
    }
    int64_t started = esp_timer_get_time();
    if (!check(esp_vision_runtime_load_model(demo.runtime, *id), "load")) {
        return false;
    }
    printf("LOAD case=%s us=%lld\n", c.name, (long long)(esp_timer_get_time() - started));
    return true;
}
static bool submit(const native_tensor_spec *spec, bool tracking, void *cookie, esp_vision_request_id_t *id)
{
    esp_vision_input_t input;
    if (!input_for(spec, tracking, 0, &input)) {
        return false;
    }
    auto status = esp_vision_runtime_submit(demo.runtime, &input, cookie, id);
    if (status != ESP_VISION_RUN_OK) {
        discard_unaccepted(input);
        return check(status, "submit");
    }
    ++demo.accepted;
    return true;
}
static bool frame(uint32_t epoch, const native_tensor_spec *spec = nullptr)
{
    esp_vision_input_t input;
    if (!input_for(spec, false, epoch, &input)) {
        return false;
    }
    uint32_t before = demo.continuous;
    auto status = esp_vision_runtime_offer(demo.runtime, epoch, &input);
    if (status != ESP_VISION_RUN_OK) {
        discard_unaccepted(input);
        return check(status, "offer");
    }
    ++demo.accepted;
    int64_t deadline = esp_timer_get_time() + TIMEOUT_US;
    while (demo.continuous == before) {
        poll();
        if (demo.failed) {
            return false;
        }
        if (esp_timer_get_time() > deadline) {
            return fail("continuous timeout");
        }
        vTaskDelay(1);
    }
    return demo.last_epoch == epoch || fail("wrong source epoch");
}
static bool reject_stale_frame(uint32_t previous, uint32_t active, const native_tensor_spec *spec)
{
    esp_vision_input_t input;
    if (!input_for(spec, false, previous, &input)) {
        return false;
    }
    const auto *slot = static_cast<const InputSlot *>(input.release_context);
    const unsigned released = demo.releases.load();
    // Check both an expired binding and a stale source tagged with that binding.
    const uint32_t epochs[] = {previous, active};
    for (uint32_t epoch : epochs) {
        const auto status = esp_vision_runtime_offer(demo.runtime, epoch, &input);
        if (status == ESP_VISION_RUN_OK) {
            ++demo.accepted;
            return fail("stale offer accepted");
        }
        if (status != ESP_VISION_RUN_NOT_READY || !slot->busy.load() || demo.releases.load() != released) {
            discard_unaccepted(input);
            return fail("stale offer rejection or ownership");
        }
    }
    discard_unaccepted(input);
    return true;
}
static bool start(const esp_vision_runtime_plan_t &plan, Event *event)
{
    const esp_vision_runtime_source_t source = {};
    esp_vision_runtime_binding_t binding;
    if (!check(esp_vision_runtime_start(demo.runtime, &source, &plan, &binding), "start")) {
        return false;
    }
    event->epoch = binding.epoch;
    event->needs_init = binding.needs_init;
    printf("RUNTIME_STATE RUNNING epoch=%lu\n", (unsigned long)binding.epoch);
    return esp_vision_runtime_get_state(demo.runtime) == ESP_VISION_RUNTIME_RUNNING || fail("start state");
}
static bool stop(void)
{
    if (!check(esp_vision_runtime_stop(demo.runtime), "stop")) {
        return false;
    }
    printf("RUNTIME_STATE IDLE\n");
    return esp_vision_runtime_get_state(demo.runtime) == ESP_VISION_RUNTIME_IDLE || fail("stop state");
}
static bool retire(uint32_t id)
{
    return check(esp_vision_runtime_unload_model(demo.runtime, id), "unload") && check(esp_vision_runtime_unregister_model(demo.runtime, id), "unregister");
}
static bool select_demo_roi(const esp_vision_output_t *, uint32_t target,
                            esp_vision_region_t *region, void *)
{
    // A fixed selector exercises real cropped inference even when the synthetic
    // first-stage image has no detections. This is not a positive accuracy test.
    *region = SEED;
    return target == 0;
}
static bool run_roi_pipeline(const Case &first, const Case &second)
{
    uint32_t models[2] = {};
    native_tensor_spec unused{};
    if (!load(first, &models[0], &unused) || !load(second, &models[1], &unused)) {
        return false;
    }
    auto plan = plan_for(models[0], first.family);
    plan.stage_count = 2;
    plan.stages[1] = plan_for(models[1], second.family).stages[0];
    plan.stages[1].input_stage = 0;
    plan.stages[1].select = select_demo_roi;
    demo.expected_calls = 2;
    Event event{};
    esp_vision_request_id_t job;
    const bool good = start(plan, &event) && submit(nullptr, false, &demo, &job) &&
                      wait(job) && stop() && retire(models[0]) && retire(models[1]);
    if (good) {
        demo.expected_calls = 1;
        printf("ROI_PIPELINE_PASS first=%s second=%s calls=2 fixed_roi=0.25,0.25,0.5,0.5\n", first.name, second.name);
    }
    return good;
}
static bool run_case(const Case &c, unsigned round)
{
    uint32_t model = 0;
    native_tensor_spec spec = {};
    if (!load(c, &model, &spec)) {
        return false;
    }
    const auto plan = plan_for(model, c.family);
    Event event;
    if (!start(plan, &event)) {
        return false;
    }
    auto input_spec = c.family == ESP_VISION_MODEL_TFLITE ? &spec : nullptr;
    for (unsigned i = 0; i < CONFIG_NATIVE_FRAMES; ++i) {
        esp_vision_request_id_t id;
        Event event;
        if (!submit(input_spec, c.family == ESP_VISION_MODEL_NANOTRACK, (void *)&c, &id) || !wait(id, &event)) {
            return false;
        }
        if (event.cookie != &c) {
            return fail("one-shot cookie");
        }
    }
    if (c.family != ESP_VISION_MODEL_TFLITE) {
        if (c.family == ESP_VISION_MODEL_NANOTRACK) {
            if (event.needs_init != 1) {
                return fail("tracking needs_init");
            }
            if (!check(esp_vision_runtime_seed(demo.runtime, event.epoch, 0, &SEED), "seed")) {
                return false;
            }
        }
        for (unsigned i = 0; i < CONFIG_NATIVE_FRAMES; ++i)if (!frame(event.epoch)) {
                return false;
            }
        printf("MANUAL_PASS case=%s epoch=%lu\n", c.name, (unsigned long)event.epoch);
    }
    if (!stop()) {
        return false;
    }
    if (c.family == ESP_VISION_MODEL_NANOTRACK) {
        Event restarted;
        if (!start(plan, &restarted)) {
            return false;
        }
        if (restarted.needs_init != 1) {
            return fail("tracking restart needs_init");
        }
        if (!check(esp_vision_runtime_seed(demo.runtime, restarted.epoch, 0, &SEED), "restart seed") ||
                !frame(restarted.epoch)) {
            return false;
        }
        printf("TRACK_RESTART_PASS needs_init=%lu epoch=%lu\n",
               (unsigned long)restarted.needs_init, (unsigned long)restarted.epoch);
        if (!stop()) {
            return false;
        }
    }
    if (!retire(model)) {
        return false;
    }
    printf("CASE_PASS round=%u case=%s\n", round, c.name);
    return true;
}
static bool switch_models(const Case &a, const Case &b)
{
    const Case *pair[] = {&a, &b};
    uint32_t models[2];
    native_tensor_spec specs[2] = {};
    for (int i = 0; i < 2; ++i)if (!load(*pair[i], &models[i], &specs[i])) {
            return false;
        }
    esp_vision_runtime_plan_t plans[] = {plan_for(models[0], a.family), plan_for(models[1], b.family)};
    Event event;
    if (!start(plans[0], &event)) {
        return false;
    }
    if (!frame(event.epoch, a.family == ESP_VISION_MODEL_TFLITE ? &specs[0] : nullptr)) {
        return false;
    }
    int old = 0;
    for (int next : {
                1, 0, 1
            }) {
        esp_vision_request_id_t pending;
        Event once;
        const auto *previous_input = pair[old]->family == ESP_VISION_MODEL_TFLITE ? &specs[old] : nullptr;
        if (!submit(previous_input, false, (void *)pair[old], &pending)) {
            return false;
        }
        uint32_t previous = event.epoch;
        if (!wait(pending, &once) || !stop() || !start(plans[next], &event)) {
            return false;
        }
        if (event.epoch == previous || once.cookie != pair[old]) {
            return fail("switch epoch/cookie");
        }
        if (!reject_stale_frame(previous, event.epoch, previous_input)) {
            return false;
        }
        printf("STALE_OFFER_PASS from=%s to=%s epoch=%lu\n", pair[old]->name, pair[next]->name, (unsigned long)previous);
        if (!frame(event.epoch, pair[next]->family == ESP_VISION_MODEL_TFLITE ? &specs[next] : nullptr)) {
            return false;
        }
        printf("SWITCH_PASS from=%s to=%s epoch=%lu\n", pair[old]->name, pair[next]->name, (unsigned long)event.epoch);
        old = next;
    }
    return stop() && retire(models[0]) && retire(models[1]);
}
extern "C" void app_main(void)
{
    if (native_console_init() != ESP_OK) {
        printf("ALL_IN_ONE_DONE status=FAIL reason=console_init\n");
        return;
    }
#ifdef CONFIG_NATIVE_S0_BENCHMARK
    // The host may flush its receive buffer while completing CDC open after
    // asserting DTR. Let it finish before emitting the measurement identity.
    vTaskDelay(pdMS_TO_TICKS(250));
    if (!s0_test_output_init()) {
        printf("S0_OUTPUT_INIT_FAILED\n");
        return;
    }
    s0_test_identity();
    s0_benchmark_run();
    s0_test_control_wait();
    return;
#endif
    char elf_sha256[65];
    native_elf_sha256(elf_sha256);
    printf("NATIVE_ALL_IN_ONE_BEGIN synthetic_rgb565=160x120 rounds=%d frames=%d elf_sha256=%s\n",
           CONFIG_NATIVE_ROUNDS, CONFIG_NATIVE_FRAMES, elf_sha256);
    if (native_rom_vfs_register() != ESP_OK) {
        printf("ALL_IN_ONE_DONE status=FAIL reason=rom_vfs\n");
        return;
    }
    bool chosen[CASE_COUNT] = {};
    unsigned count = 0, skipped = 0;
    bool good = validate_selection();
    for (size_t i = 0; good && i < CASE_COUNT; ++i)if (selected(cases[i].name)) {
            bool missing = false;
            good = available(cases[i], &missing);
            if (missing) {
                ++skipped;
            } else if (good) {
                chosen[i] = true;
                ++count;
            }
        }
    if (!count) {
        good = fail("no available models");
    }
#ifdef CONFIG_NATIVE_REQUIRE_ALL
    if (skipped) {
        good = fail("strict selected assets missing");
    }
#endif
    bool image_switch = false, tensor_switch = false, backend_switch = false, roi_pipeline = false;
    if (good) {
        esp_vision_runtime_config_t cfg = {};
        cfg.queue_depth = 2;
        cfg.completion_count = 4;
        cfg.max_calls = 2;
        cfg.result_bytes = 131072;
        cfg.state_bytes = 16384;
        demo.runtime = esp_vision_runtime_create(&cfg);
        if (!demo.runtime) {
            good = fail("worker allocation");
        }
        for (auto &slot : demo.inputs)if (good) {
                slot.data = (uint8_t*)heap_caps_malloc(INPUT_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (!slot.data) {
                    good = fail("input pool allocation");
                }
            }
        for (unsigned round = 1; good && round <= CONFIG_NATIVE_ROUNDS; ++round)for (size_t i = 0; good && i < CASE_COUNT; ++i)if (chosen[i]) {
                    good = run_case(cases[i], round);
                }
        const Case *images[2] = {}, *tensors[2] = {};
        unsigned ni = 0, nt = 0;
        for (size_t i = 0; i < CASE_COUNT; ++i)if (chosen[i]) {
                if (cases[i].family == ESP_VISION_MODEL_TFLITE) {
                    if (nt < 2) {
                        tensors[nt++] = &cases[i];
                    }
                } else if (cases[i].family != ESP_VISION_MODEL_NANOTRACK && ni < 2) {
                    images[ni++] = &cases[i];
                }
            }
        if (good && ni == 2) {
            good = switch_models(*images[0], *images[1]);
            image_switch = good;
            // Raw tensor output can use almost the entire result slot. The
            // bounded demonstration uses two typed-result image profiles.
            if (good && images[0]->family != ESP_VISION_MODEL_ESPDL && images[1]->family != ESP_VISION_MODEL_ESPDL) {
                good = run_roi_pipeline(*images[0], *images[1]);
                roi_pipeline = good;
            }
        }
        if (good && nt == 2) {
            good = switch_models(*tensors[0], *tensors[1]);
            tensor_switch = good;
        }
        if (good && ni && nt) {
            good = switch_models(*images[0], *tensors[0]);
            backend_switch = good;
        }
    }
    if (demo.runtime) {
        demo.closing = true;
        if (esp_vision_runtime_get_state(demo.runtime) == ESP_VISION_RUNTIME_RUNNING && !stop()) {
            abort();
        }
        if (!check(esp_vision_runtime_close(demo.runtime), "close")) {
            abort();
        }
        printf("RUNTIME_STATE CLOSED\n");
        poll();
        if (!check(esp_vision_runtime_destroy(demo.runtime), "destroy")) {
            abort();
        }
        demo.runtime = nullptr;
        printf("RUNTIME_CLOSED accepted=%u released=%u\n", demo.accepted, demo.releases.load());
    }

    for (auto &slot : demo.inputs) {
        if (slot.busy.load()) {
            fail("input still borrowed after close");
        }
        heap_caps_free(slot.data);
        slot.data = nullptr;
    }
    if (demo.accepted != demo.releases.load()) {
        fail("input ownership count");
    }
    if (native_rom_vfs_unregister() != ESP_OK) {
        fail("VFS still open");
    }
    printf("ALL_IN_ONE_DONE status=%s selected=%u skipped=%u image_switch=%d tensor_switch=%d backend_switch=%d roi_pipeline=%d hardware_camera=0\n", good && !demo.failed ? (skipped ? "PARTIAL" : "PASS") : "FAIL", count, skipped, image_switch, tensor_switch, backend_switch, roi_pipeline);
}
