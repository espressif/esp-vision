/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "vision_models.h"
#include "esp_heap_caps.h"
#include "esp_vision_libs/model/model.h"
#include "esp_vision_libs/task/classification.h"
#include "esp_vision_libs/task/detection.h"
#include "esp_vision_libs/task/pose.h"
#include "esp_vision_libs/task/ocr.h"
#include "esp_vision_libs/task/tracking.h"
extern "C" {
#include "vision_runtime_internal.h"
}

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>
#include <unistd.h>

struct esp_vision_libs_context {
    int children = 0;
};

struct esp_vision_libs_model {
    esp_vision_libs_context_t context = nullptr;
    esp_vision_libs_model_info_t info{};
};

struct esp_vision_libs_tracker {
    esp_vision_libs_context_t context = nullptr;
    unsigned id = 0;
    unsigned updates = 0;
    esp_vision_libs_rect_t seed{};
    const void *borrowed_search = nullptr;
    const void *borrowed_head = nullptr;
    bool initialized = false;
    bool failed = false;
};

namespace {

struct MockState {
    esp_vision_libs_model_config_t model_config{};
    size_t psram_block = 0, internal_block = 4 * 1024 * 1024;
    size_t model_load_calls = 0, force_arena_below = SIZE_MAX;
    esp_vision_libs_status_t force_model_load = ESP_VISION_LIBS_OK;
    size_t task_max_results = 0;
    esp_vision_libs_tensor_info_t tensor_info{};
    int ocr_detect_calls = 0;
    esp_vision_libs_image_view_t ocr_image{};
    int classify_calls = 0;
    size_t ocr_detect_top_k = 0;
    size_t classify_top_k = 0;
    size_t ocr_detect_count = 0;
    size_t text_size = 0;
    size_t text_offset = 3;
    size_t text_length = 5;
    int tensor_variant = 0;
    bool invalid_text_ref = false;
    unsigned last_tracker = 0;
    esp_vision_libs_status_t next_init = ESP_VISION_LIBS_OK;
    esp_vision_libs_status_t next_update = ESP_VISION_LIBS_OK;
} mock;
int model_unload_calls = 0;
int tracker_create_calls = 0;
int tracker_init_calls = 0;
int tracker_update_calls = 0;
int tracker_destroy_calls = 0;
std::vector<esp_vision_libs_tracker_t> live_trackers;

constexpr uint8_t kAsset[] = {0x45, 0x53, 0x50, 0x44, 0x4c};
constexpr uint8_t kText[] = {'x', 'y', 'z', 'A', 0, 0xe4, 0xbd, 0xa0, 0xf0, 0x9f, 0x98, 0x80, 's', 'u', 'f'};

std::string make_asset_file()
{
    const char *directory = std::getenv("TMPDIR");
    assert(directory && *directory);
    std::string pattern = std::string(directory) + "/vision-model-XXXXXX";
    std::vector<char> path(pattern.begin(), pattern.end());
    path.push_back('\0');
    const int fd = mkstemp(path.data());
    assert(fd >= 0);
    assert(write(fd, kAsset, sizeof(kAsset)) == static_cast<ssize_t>(sizeof(kAsset)));
    assert(close(fd) == 0);
    return path.data();
}

void set_path(char (&path)[256], const std::string &value)
{
    assert(value.size() < sizeof(path));
    std::memcpy(path, value.c_str(), value.size() + 1);
}

esp_vision_input_t image_input()
{
    static uint8_t pixels[8 * 8 * 2] {};
    esp_vision_input_t input{};
    input.data = pixels;
    input.bytes = sizeof(pixels);
    input.kind = ESP_VISION_INPUT_RGB565;
    input.width = 8;
    input.height = 8;
    input.stride = 16;
    return input;
}

esp_vision_input_t padded_image_input(size_t bytes)
{
    esp_vision_input_t input = image_input();
    input.bytes = bytes;
    input.width = 5;
    input.height = 4;
    input.stride = 12;
    return input;
}

void reset_mock()
{
    mock = {};
    model_unload_calls = 0;
    tracker_create_calls = 0;
    tracker_init_calls = 0;
    tracker_update_calls = 0;
    tracker_destroy_calls = 0;
    assert(live_trackers.empty());
    mock.text_size = sizeof(kText);
    mock.text_offset = 3;
    mock.text_length = 5;
    mock.ocr_detect_count = 1;
    mock.tensor_variant = 0;
}

void test_ocr_recognition_bytes_ref()
{
    reset_mock();
    const std::string path = make_asset_file();
    esp_vision_model_config_t config;
    esp_vision_model_config_init(&config, ESP_VISION_MODEL_OCR_REC);
    set_path(config.paths[0], path);
    set_path(config.dictionary, path);

    const auto *operations = esp_vision_model_operations();
    void *model = nullptr;
    assert(operations->load(&config, sizeof(config), &model) == ESP_VISION_RUN_OK);
    assert(model);

    const esp_vision_input_t input = image_input();
    esp_vision_model_parameters_t parameters{};
    uint8_t output_bytes[sizeof(esp_vision_text_result_t) + 32] {};
    esp_vision_output_t output{output_bytes, sizeof(output_bytes), 0, 0,
                               ESP_VISION_RESULT_TEXT, false};
    assert(operations->run(model, nullptr, &input, nullptr, &parameters, &output) == ESP_VISION_RUN_OK);
    auto *header = reinterpret_cast<const esp_vision_text_result_t *>(output.data);
    const uint8_t expected[] = {'A', 0, 0xe4, 0xbd, 0xa0};
    assert(output.kind == ESP_VISION_RESULT_TEXT);
    assert(output.count == 1);
    assert(output.bytes == sizeof(*header) + sizeof(expected));
    assert(header->bytes == sizeof(expected));
    assert(std::memcmp(output.data + sizeof(*header), expected, sizeof(expected)) == 0);
    assert(!output.truncated);

    // Exercise every exact byte capacity through ASCII, an embedded NUL,
    // a three-byte character and a four-byte character, with a trailing guard.
    mock.text_length = 9;
    const size_t expected_prefix[] = {0, 1, 2, 2, 2, 5, 5, 5, 5, 9};
    const uint8_t full_text[] = {'A', 0, 0xe4, 0xbd, 0xa0, 0xf0, 0x9f, 0x98, 0x80};
    for (size_t capacity = 0; capacity <= sizeof(full_text); ++capacity) {
        std::memset(output_bytes, 0xa5, sizeof(output_bytes));
        output.capacity = sizeof(*header) + capacity;
        output.count = output.bytes = 0;
        output.truncated = false;
        assert(operations->run(model, nullptr, &input, nullptr, &parameters, &output) == ESP_VISION_RUN_OK);
        assert(output.count == 1 && header->bytes == expected_prefix[capacity]);
        assert(output.bytes == sizeof(*header) + expected_prefix[capacity]);
        assert(output.truncated == (capacity < sizeof(full_text)));
        assert(std::memcmp(output.data + sizeof(*header), full_text, expected_prefix[capacity]) == 0);
        for (size_t i = output.bytes; i < sizeof(output_bytes); ++i) {
            assert(output_bytes[i] == 0xa5);
        }
    }
    output.capacity = sizeof(output_bytes);
    mock.invalid_text_ref = true;
    output.count = output.bytes = 0;
    assert(operations->run(model, nullptr, &input, nullptr, &parameters, &output) != ESP_VISION_RUN_OK);
    assert(operations->unload(&model) == ESP_VISION_RUN_OK && !model);
    std::remove(path.c_str());
}

void test_ocr_detection_top_k_and_capacity()
{
    reset_mock();
    const std::string path = make_asset_file();
    esp_vision_model_config_t config;
    esp_vision_model_config_init(&config, ESP_VISION_MODEL_OCR_DET);
    set_path(config.paths[0], path);
    const auto *operations = esp_vision_model_operations();
    void *model = nullptr;
    assert(operations->load(&config, sizeof(config), &model) == ESP_VISION_RUN_OK);
    assert(model);
    assert(mock.task_max_results > 0);

    const esp_vision_input_t input = image_input();
    esp_vision_model_parameters_t parameters{};
    std::vector<uint8_t> output_bytes(128 * 1024);
    esp_vision_output_t output{output_bytes.data(), output_bytes.size(), 0, 0,
                               ESP_VISION_RESULT_TEXT_REGIONS, false};
    mock.ocr_detect_count = 2;
    assert(operations->run(model, nullptr, &input, nullptr, &parameters, &output) == ESP_VISION_RUN_OK);
    assert(mock.ocr_detect_top_k == mock.task_max_results);
    assert(output.count == 2 && !output.truncated);

    esp_vision_input_t padded = padded_image_input(46);
    assert(operations->run(model, nullptr, &padded, nullptr, &parameters, &output) == ESP_VISION_RUN_OK);
    assert(mock.ocr_image.data == padded.data && mock.ocr_image.size_bytes == 46);
    assert(mock.ocr_image.width == 5 && mock.ocr_image.height == 4 && mock.ocr_image.stride_bytes == 12);
    const esp_vision_region_t roi{0.2f, 0.25f, 0.6f, 0.5f};
    assert(operations->run(model, nullptr, &padded, &roi, &parameters, &output) == ESP_VISION_RUN_OK);
    assert(mock.ocr_image.data == static_cast<const uint8_t *>(padded.data) + 14);
    assert(mock.ocr_image.size_bytes == 18 && mock.ocr_image.width == 3 && mock.ocr_image.height == 2);
    assert(mock.ocr_image.stride_bytes == 12 && mock.ocr_image.format == ESP_VISION_LIBS_RGB565_LE);
    const int calls_before_short_stride = mock.ocr_detect_calls;
    padded.bytes = 45;
    assert(operations->run(model, nullptr, &padded, nullptr, &parameters, &output) == ESP_VISION_RUN_INVALID);
    assert(mock.ocr_detect_calls == calls_before_short_stride);

    const size_t visible_limit = output.capacity / sizeof(esp_vision_detection_t);
    assert(visible_limit > 2);
    parameters.topk = static_cast<uint32_t>(visible_limit);
    mock.ocr_detect_count = visible_limit + 1;
    assert(operations->run(model, nullptr, &input, nullptr, &parameters, &output) == ESP_VISION_RUN_OK);
    assert(mock.ocr_detect_top_k == visible_limit + 1);
    assert(output.count == visible_limit && output.truncated);

    const int calls_before_invalid = mock.ocr_detect_calls;
    parameters.topk = static_cast<uint32_t>(visible_limit + 1);
    assert(operations->run(model, nullptr, &input, nullptr, &parameters, &output) != ESP_VISION_RUN_OK);
    assert(mock.ocr_detect_calls == calls_before_invalid);

    parameters.topk = 1;
    output.data = nullptr;
    output.capacity = 0;
    mock.ocr_detect_count = 1;
    assert(operations->run(model, nullptr, &input, nullptr, &parameters, &output) == ESP_VISION_RUN_OK);
    assert(output.count == 0 && output.bytes == 0 && output.truncated);
    assert(operations->unload(&model) == ESP_VISION_RUN_OK && !model);
    std::remove(path.c_str());
}

void test_classification_top_k_upper_bound()
{
    reset_mock();
    const std::string path = make_asset_file();
    esp_vision_model_config_t config;
    esp_vision_model_config_init(&config, ESP_VISION_MODEL_IMAGENET);
    set_path(config.paths[0], path);
    const auto *operations = esp_vision_model_operations();
    void *model = nullptr;
    assert(operations->load(&config, sizeof(config), &model) == ESP_VISION_RUN_OK);
    assert(model);

    const esp_vision_input_t input = image_input();
    esp_vision_model_parameters_t parameters{};
    uint8_t data[sizeof(esp_vision_classification_result_t)] {};
    esp_vision_output_t output{data, sizeof(data), 0, 0, ESP_VISION_RESULT_CLASSIFICATION, false};
    parameters.topk = 1000;
    assert(operations->run(model, nullptr, &input, nullptr, &parameters, &output) == ESP_VISION_RUN_OK);
    assert(mock.classify_top_k == 1000);
    esp_vision_input_t padded = padded_image_input(46);
    assert(operations->run(model, nullptr, &padded, nullptr, &parameters, &output) == ESP_VISION_RUN_OK);
    const int padded_calls = mock.classify_calls;
    padded.bytes = 45;
    assert(operations->run(model, nullptr, &padded, nullptr, &parameters, &output) == ESP_VISION_RUN_INVALID);
    assert(mock.classify_calls == padded_calls);
    const int calls_before_invalid = mock.classify_calls;
    parameters.topk = 1001;
    assert(operations->run(model, nullptr, &input, nullptr, &parameters, &output) != ESP_VISION_RUN_OK);
    assert(mock.classify_calls == calls_before_invalid);

    assert(operations->unload(&model) == ESP_VISION_RUN_OK && !model);
    std::remove(path.c_str());
}

void test_raw_tensor_metadata_checked_during_load()
{
    const std::string path = make_asset_file();
    esp_vision_model_config_t config;
    esp_vision_model_config_init(&config, ESP_VISION_MODEL_ESPDL);
    set_path(config.paths[0], path);

    const auto *operations = esp_vision_model_operations();
    for (int variant = 0; variant <= 8; ++variant) {
        reset_mock();
        mock.tensor_variant = variant;
        void *model = nullptr;
        const esp_vision_run_status_t status = operations->load(&config, sizeof(config), &model);
        assert(model);
        if (variant == 0 || variant == 7 || variant == 8) {
            assert(status == ESP_VISION_RUN_OK);
        } else {
            assert(status == ESP_VISION_RUN_UNSUPPORTED);
        }
        assert(operations->unload(&model) == ESP_VISION_RUN_OK && !model);
        assert(model_unload_calls == 1);
    }
    std::remove(path.c_str());
}

void test_tflite_arena_probe_and_bounded_retry()
{
    constexpr size_t MiB = 1024 * 1024;
    const std::string path = make_asset_file();
    esp_vision_model_config_t config;
    esp_vision_model_config_init(&config, ESP_VISION_MODEL_TFLITE);
    set_path(config.paths[0], path);
    const auto *operations = esp_vision_model_operations();
    struct Scenario {
        size_t psram, internal, force_below, limit, calls;
        esp_vision_libs_status_t failure;
        esp_vision_run_status_t result;
    };
    const Scenario scenarios[] = {
        {32 * MiB, MiB, SIZE_MAX, 16 * MiB, 1, ESP_VISION_LIBS_OK, ESP_VISION_RUN_OK},
        {8 * MiB, MiB, SIZE_MAX, 8 * MiB - 16384, 1, ESP_VISION_LIBS_OK, ESP_VISION_RUN_OK},
        {0, 128 * 1024, SIZE_MAX, 112 * 1024, 1, ESP_VISION_LIBS_OK, ESP_VISION_RUN_OK},
        {0, 0, SIZE_MAX, 0, 0, ESP_VISION_LIBS_OK, ESP_VISION_RUN_NO_MEMORY},
        {8 * MiB, MiB, 5 * MiB, (8 * MiB - 16384) / 2, 2, ESP_VISION_LIBS_OK, ESP_VISION_RUN_OK},
        {8 * MiB, MiB, 1, (8 * MiB - 16384) / 2, 2, ESP_VISION_LIBS_OK, ESP_VISION_RUN_NO_MEMORY},
        {8 * MiB, MiB, SIZE_MAX, 8 * MiB - 16384, 1, ESP_VISION_LIBS_UNSUPPORTED, ESP_VISION_RUN_UNSUPPORTED}
    };
    for (const auto &scenario : scenarios) {
        reset_mock();
        mock.psram_block = scenario.psram;
        mock.internal_block = scenario.internal;
        mock.force_arena_below = scenario.force_below;
        mock.force_model_load = scenario.failure;
        void *model = nullptr;
        assert(operations->load(&config, sizeof(config), &model) == scenario.result);
        assert(mock.model_config.arena_limit_bytes == scenario.limit);
        assert(mock.model_load_calls == scenario.calls);
        assert(operations->unload(&model) == ESP_VISION_RUN_OK && !model);
        assert(model_unload_calls == (scenario.result == ESP_VISION_RUN_OK ? 1 : 0));
    }
    std::remove(path.c_str());
}

void step_until_idle(esp_vision_runtime_core_t *runtime)
{
    for (unsigned step = 0; step < 24; ++step) {
        if (!esp_vision_runtime_core_step(runtime)) {
            return;
        }
    }
    assert(false);
}

struct TrackingResult {
    esp_vision_run_status_t status, call_status;
    uint32_t epoch, needs_init;
    size_t calls;
    float x;
};

void receive_tracking(const esp_vision_runtime_completion_t *completion, void *context)
{
    auto &out = *static_cast<TrackingResult *>(context);
    out = {completion->status, ESP_VISION_RUN_NOT_READY, completion->source_epoch,
           completion->needs_init, completion->call_count, 0
          };
    if (out.calls) {
        assert(out.calls == 1);
        const auto &call = completion->calls[0];
        out.call_status = call.status;
        if (call.status == ESP_VISION_RUN_OK) {
            assert(call.output.kind == ESP_VISION_RESULT_TRACKING && call.output.count == 1);
            assert(call.output.bytes == sizeof(esp_vision_detection_t));
            esp_vision_detection_t detection;
            std::memcpy(&detection, call.output.data, sizeof(detection));
            out.x = detection.region.x;
        }
    }
}

void test_tracker_reuses_idle_models_without_reusing_tracking_state()
{
    reset_mock();
    const std::string template_path = make_asset_file();
    const std::string search_path = make_asset_file();
    const std::string head_path = make_asset_file();
    esp_vision_model_config_t config;
    esp_vision_model_config_init(&config, ESP_VISION_MODEL_NANOTRACK);
    set_path(config.paths[0], template_path);
    set_path(config.paths[1], search_path);
    set_path(config.paths[2], head_path);
    struct ReadLease {
        unsigned begun = 0, finished = 0;
    } reads;
    config.io.context = &reads;
    config.io.begin = [](const char *, void *context) {
        auto &lease = *static_cast<ReadLease *>(context);
        assert(lease.begun == lease.finished);
        ++lease.begun;
        return ESP_VISION_RUN_OK;
    };
    config.io.finish = [](const char *, void *context) {
        auto &lease = *static_cast<ReadLease *>(context);
        assert(++lease.finished == lease.begun);
        return true;
    };

    esp_vision_runtime_core_config_t resources{};
    resources.queue_depth = 1;
    resources.completion_count = 2;
    resources.max_calls = 1;
    resources.result_bytes = 32;
    resources.state_bytes = 64;
    // The real core is stepped by this single test thread.
    resources.lock = resources.unlock = [](void *) {};
    auto *runtime = esp_vision_runtime_core_create(&resources);
    assert(runtime);
    uint32_t model = 0;
    assert(esp_vision_runtime_core_register_model(runtime, esp_vision_model_operations(),
                                                  &config, sizeof(config), &model) == ESP_VISION_RUN_OK);
    assert(esp_vision_runtime_core_load_model(runtime, model) == ESP_VISION_RUN_OK);
    assert(tracker_create_calls == 1);

    const esp_vision_runtime_source_t source{};
    esp_vision_runtime_plan_t plan{};
    plan.stage_count = 1;
    plan.stages[0].model = model;
    plan.stages[0].input_stage = -1;
    plan.stages[0].max_targets = 1;
    plan.stages[0].output_bytes = sizeof(esp_vision_detection_t);
    esp_vision_request_id_t request = 0;
    auto control = [&] {
        step_until_idle(runtime);
        esp_vision_runtime_completion_t result{};
        assert(esp_vision_runtime_core_take_control(runtime, &result) && result.id == request);
        assert(result.status == ESP_VISION_RUN_OK);
        return result;
    };
    auto bind = [&] {
        assert(esp_vision_runtime_core_bind(runtime, &source, &plan, &request) == ESP_VISION_RUN_OK);
        auto result = control();
        assert(result.source_epoch && result.needs_init == 1);
        return result.source_epoch;
    };

    uint8_t pixels[32 * 32 * 2] {};
    esp_vision_input_t input{};
    input.data = pixels;
    input.bytes = sizeof(pixels);
    input.kind = ESP_VISION_INPUT_RGB565;
    input.width = input.height = 32;
    input.stride = 64;
    auto dispatch = [&] {
        step_until_idle(runtime);
        TrackingResult result{};
        assert(esp_vision_runtime_core_dispatch(runtime, receive_tracking, &result));
        assert(!esp_vision_runtime_core_dispatch(runtime, receive_tracking, &result));
        return result;
    };
    auto stream_frame = [&](uint32_t epoch) {
        input.source_epoch = epoch;
        assert(esp_vision_runtime_core_offer(runtime, epoch, &input) == ESP_VISION_RUN_OK);
        auto result = dispatch();
        assert(result.epoch == epoch);
        return result;
    };
    auto one_shot = [&](const esp_vision_region_t &seed) {
        auto job = input;
        job.source_epoch = 0;
        job.has_seed = true;
        job.seed = seed;
        assert(esp_vision_runtime_core_submit(runtime, &job, nullptr, &request) == ESP_VISION_RUN_OK);
        return dispatch();
    };
    auto success_at = [](const TrackingResult & result, float x) {
        assert(result.status == ESP_VISION_RUN_OK && result.call_status == ESP_VISION_RUN_OK && result.x == x);
    };

    const uint32_t first = bind();
    const esp_vision_region_t stream_seed{2.0f / 32, 3.0f / 32, 0.375f, 0.375f};
    esp_vision_region_t job_seed{14.0f / 32, 0.25f, 0.375f, 0.375f};
    assert(esp_vision_runtime_core_seed(runtime, first, 0, &stream_seed) == ESP_VISION_RUN_OK);
    success_at(stream_frame(first), stream_seed.x);
    const unsigned tracking_handle = mock.last_tracker;
    unsigned job_handle = 0;
    for (unsigned i = 0; i < 3; ++i) {
        job_seed.x += 1.0f / 32;
        success_at(one_shot(job_seed), job_seed.x);
        if (!job_handle) {
            job_handle = mock.last_tracker;
        }
        assert(mock.last_tracker == job_handle && job_handle != tracking_handle);
        success_at(stream_frame(first), stream_seed.x + (i + 1) / 32.0f);
        assert(mock.last_tracker == tracking_handle);
    }
    assert(tracker_create_calls == 2 && tracker_init_calls == 4 && tracker_update_calls == 7);
    assert(esp_vision_runtime_core_stop(runtime, &request) == ESP_VISION_RUN_OK);
    control();
    assert(live_trackers.size() == 1 && tracker_destroy_calls == 1);
    const uint32_t second = bind();
    assert(second != first);
    assert(esp_vision_runtime_core_seed(runtime, first, 0, &stream_seed) == ESP_VISION_RUN_NOT_READY);
    assert(esp_vision_runtime_core_offer(runtime, first, &input) == ESP_VISION_RUN_NOT_READY);
    const auto unseeded = stream_frame(second);
    assert(unseeded.status == ESP_VISION_RUN_PARTIAL && unseeded.needs_init == 1 && unseeded.calls == 0);
    assert(tracker_init_calls == 4 && tracker_update_calls == 7);

    mock.next_init = ESP_VISION_LIBS_BACKEND_ERROR;
    const auto init_failure = one_shot(job_seed);
    assert(init_failure.status == ESP_VISION_RUN_PARTIAL && init_failure.call_status == ESP_VISION_RUN_FAILED);
    assert(init_failure.needs_init == 1 && tracker_update_calls == 7);
    assert(live_trackers.empty() && tracker_destroy_calls == 2);
    success_at(one_shot(job_seed), job_seed.x);
    assert(tracker_create_calls == 3 && live_trackers.size() == 1);

    mock.next_update = ESP_VISION_LIBS_BACKEND_ERROR;
    const auto update_failure = one_shot(job_seed);
    assert(update_failure.status == ESP_VISION_RUN_PARTIAL && update_failure.call_status == ESP_VISION_RUN_FAILED);
    assert(live_trackers.empty() && tracker_destroy_calls == 3);
    assert(esp_vision_runtime_core_seed(runtime, second, 0, &job_seed) == ESP_VISION_RUN_OK);
    success_at(stream_frame(second), job_seed.x);
    assert(tracker_create_calls == 4);

    assert(esp_vision_runtime_core_stop(runtime, &request) == ESP_VISION_RUN_OK);
    control();
    assert(live_trackers.size() == 1);
    assert(esp_vision_runtime_core_unload_model(runtime, model) == ESP_VISION_RUN_OK);
    assert(live_trackers.empty() && tracker_destroy_calls == tracker_create_calls);
    // Search and head are read at load. Every init still leases a fresh template.
    assert(reads.begun == 2 + static_cast<unsigned>(tracker_init_calls) && reads.begun == reads.finished);
    assert(esp_vision_runtime_core_close(runtime, &request) == ESP_VISION_RUN_OK);
    control();
    assert(esp_vision_runtime_core_destroy(runtime) == ESP_VISION_RUN_OK);
    std::remove(template_path.c_str());
    std::remove(search_path.c_str());
    std::remove(head_path.c_str());
}

} // namespace

extern "C" void heap_caps_free(void *memory)
{
    for (auto tracker : live_trackers) {
        assert(memory != tracker->borrowed_search && memory != tracker->borrowed_head);
    }
    std::free(memory);
}

extern "C" size_t heap_caps_get_largest_free_block(uint32_t caps)
{
    return caps & MALLOC_CAP_SPIRAM ? mock.psram_block : mock.internal_block;
}

extern "C" void *heap_caps_aligned_alloc(size_t alignment, size_t size, uint32_t caps)
{
    assert(caps == (MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL));
    void *memory = nullptr;
    return posix_memalign(&memory, alignment, size) == 0 ? memory : nullptr;
}

extern "C" void *heap_caps_malloc(size_t size, uint32_t caps)
{
    assert(caps == (MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL));
    return std::malloc(size);
}

extern "C" esp_vision_libs_status_t esp_vision_libs_context_create(
    const esp_vision_libs_context_config_t *, esp_vision_libs_context_t *out)
{
    *out = new (std::nothrow) esp_vision_libs_context;
    return *out ? ESP_VISION_LIBS_OK : ESP_VISION_LIBS_NO_MEMORY;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_context_destroy(esp_vision_libs_context_t *context)
{
    assert((*context)->children == 0);
    delete *context;
    *context = nullptr;
    return ESP_VISION_LIBS_OK;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_model_load(
    esp_vision_libs_context_t context, const esp_vision_libs_model_config_t *config,
    esp_vision_libs_model_t *out)
{
    assert(!*out);
    mock.model_config = *config;
    ++mock.model_load_calls;
    if (mock.force_model_load != ESP_VISION_LIBS_OK) {
        return mock.force_model_load;
    }
    if (config->arena_limit_bytes > mock.force_arena_below) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    *out = new (std::nothrow) esp_vision_libs_model;
    if (!*out) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    (*out)->context = context;
    (*out)->info.backend = config->backend;
    (*out)->info.input_count = 1;
    (*out)->info.output_count = 1;
    (*out)->info.can_run_image = true;
    if (context) {
        ++context->children;
    }
    return ESP_VISION_LIBS_OK;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_model_get_info(
    esp_vision_libs_model_t model, esp_vision_libs_model_info_t *out)
{
    *out = model->info;
    return ESP_VISION_LIBS_OK;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_model_get_tensor_info(
    esp_vision_libs_model_t, esp_vision_libs_tensor_direction_t, size_t index,
    esp_vision_libs_tensor_info_t *out)
{
    if (index) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    static const int32_t dimensions[] = {2};
    static const int32_t zero_points[] = {0};
    static const int32_t invalid_zero_points[] = {-1};
    static const int32_t exponents[] = {-2};
    static const int32_t invalid_exponents[] = {127};
    static const float scales[] = {0.5f};
    mock.tensor_info = {};
    mock.tensor_info.dtype = ESP_VISION_LIBS_F32;
    mock.tensor_info.rank = 1;
    mock.tensor_info.dimensions = dimensions;
    mock.tensor_info.size_bytes = mock.tensor_variant == 1 ? 7 : 8;
    mock.tensor_info.quantization.kind = ESP_VISION_LIBS_QUANT_NONE;
    mock.tensor_info.quantization.axis = -1;
    if (mock.tensor_variant == 2) {
        mock.tensor_info.quantization.axis = 0;
    } else if (mock.tensor_variant == 3) {
        mock.tensor_info.quantization.kind = ESP_VISION_LIBS_QUANT_AFFINE;
        mock.tensor_info.quantization.count = 1;
        mock.tensor_info.quantization.scales = scales;
    } else if (mock.tensor_variant == 4) {
        mock.tensor_info.dtype = ESP_VISION_LIBS_U8;
        mock.tensor_info.size_bytes = 2;
        mock.tensor_info.quantization.kind = ESP_VISION_LIBS_QUANT_AFFINE;
        mock.tensor_info.quantization.axis = 0;
        mock.tensor_info.quantization.count = 2;
        mock.tensor_info.quantization.scales = scales;
        mock.tensor_info.quantization.zero_points = zero_points;
    } else if (mock.tensor_variant == 5) {
        mock.tensor_info.dtype = ESP_VISION_LIBS_I8;
        mock.tensor_info.quantization.kind = ESP_VISION_LIBS_QUANT_POWER_OF_TWO;
        mock.tensor_info.quantization.count = 1;
        mock.tensor_info.quantization.exponents = invalid_exponents;
    } else if (mock.tensor_variant == 6) {
        mock.tensor_info.dtype = ESP_VISION_LIBS_U8;
        mock.tensor_info.quantization.kind = ESP_VISION_LIBS_QUANT_AFFINE;
        mock.tensor_info.quantization.count = 1;
        mock.tensor_info.quantization.scales = scales;
        mock.tensor_info.quantization.zero_points = invalid_zero_points;
    } else if (mock.tensor_variant == 7) {
        mock.tensor_info.dtype = ESP_VISION_LIBS_I8;
        mock.tensor_info.size_bytes = 2;
        mock.tensor_info.quantization.kind = ESP_VISION_LIBS_QUANT_POWER_OF_TWO;
        mock.tensor_info.quantization.count = 1;
        mock.tensor_info.quantization.exponents = exponents;
    } else if (mock.tensor_variant == 8) {
        mock.tensor_info.dtype = ESP_VISION_LIBS_I8;
        mock.tensor_info.size_bytes = 2;
        mock.tensor_info.quantization.kind = ESP_VISION_LIBS_QUANT_AFFINE;
        mock.tensor_info.quantization.count = 1;
        mock.tensor_info.quantization.scales = scales;
        mock.tensor_info.quantization.zero_points = zero_points;
    }
    *out = mock.tensor_info;
    return ESP_VISION_LIBS_OK;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_model_run(
    esp_vision_libs_model_t, const esp_vision_libs_tensor_view_t *, size_t,
    esp_vision_libs_tensor_buffer_t *, size_t)
{
    return ESP_VISION_LIBS_UNSUPPORTED;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_model_run_image(
    esp_vision_libs_model_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_preprocess_config_t *,
    esp_vision_libs_tensor_buffer_t *, size_t, esp_vision_libs_preprocess_transform_t *)
{
    return ESP_VISION_LIBS_UNSUPPORTED;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_model_unload(esp_vision_libs_model_t *handle)
{
    const auto model = *handle;
    ++model_unload_calls;
    if (model->context) {
        --model->context->children;
    }
    delete model;
    *handle = nullptr;
    return ESP_VISION_LIBS_OK;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_detector_validate(
    esp_vision_libs_model_t, const esp_vision_libs_detector_config_t *config)
{
    assert(config->profile != ESP_VISION_LIBS_DETECTOR_INVALID);
    return ESP_VISION_LIBS_OK;
}
extern "C" esp_vision_libs_status_t esp_vision_libs_classifier_validate(
    esp_vision_libs_model_t, const esp_vision_libs_classifier_config_t *config,
    esp_vision_libs_classifier_validation_info_t *info)
{
    assert(config->profile == ESP_VISION_LIBS_CLASSIFIER_IMAGENET);
    if (info) {
        *info = {};
    }
    return ESP_VISION_LIBS_OK;
}
extern "C" esp_vision_libs_status_t esp_vision_libs_pose_task_validate(
    esp_vision_libs_model_t, const esp_vision_libs_pose_task_config_t *, esp_vision_libs_pose_validation_info_t *)
{
    return ESP_VISION_LIBS_OK;
}
extern "C" esp_vision_libs_status_t esp_vision_libs_ocr_detector_validate(
    esp_vision_libs_model_t, const esp_vision_libs_ocr_detector_config_t *config)
{
    assert(config->profile == ESP_VISION_LIBS_OCR_DETECT_DB);
    mock.task_max_results = config->max_results;
    return ESP_VISION_LIBS_OK;
}
extern "C" esp_vision_libs_status_t esp_vision_libs_ocr_recognizer_validate(
    esp_vision_libs_model_t, const esp_vision_libs_ocr_recognizer_config_t *config)
{
    assert(config->input.profile == ESP_VISION_LIBS_OCR_RECOGNIZE_CTC);
    assert(config->dictionary.data && config->dictionary.size_bytes == sizeof(kAsset));
    return ESP_VISION_LIBS_OK;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_detector_run(
    esp_vision_libs_model_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_detector_config_t *,
    const esp_vision_libs_detect_config_t *, esp_vision_libs_detection_buffer_t *)
{
    return ESP_VISION_LIBS_UNSUPPORTED;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_classifier_run(
    esp_vision_libs_model_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_classifier_config_t *,
    const esp_vision_libs_classify_config_t *config, esp_vision_libs_classification_buffer_t *out)
{
    ++mock.classify_calls;
    mock.classify_top_k = config->top_k;
    if (out->capacity) {
        out->items[0] = {0, 0.5f};
        out->count = 1;
    }
    return ESP_VISION_LIBS_OK;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_pose_task_run(
    esp_vision_libs_model_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_pose_task_config_t *,
    const esp_vision_libs_pose_config_t *, esp_vision_libs_pose_buffer_t *,
    esp_vision_libs_keypoint_buffer_t *)
{
    return ESP_VISION_LIBS_UNSUPPORTED;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_ocr_detector_run(
    esp_vision_libs_model_t, const esp_vision_libs_image_view_t *image, const esp_vision_libs_ocr_detector_config_t *,
    const esp_vision_libs_ocr_detect_config_t *config, esp_vision_libs_ocr_region_buffer_t *out)
{
    mock.ocr_image = *image;
    ++mock.ocr_detect_calls;
    mock.ocr_detect_top_k = config->max_results;
    out->count = mock.ocr_detect_count;
    for (size_t i = 0; i < out->count && i < out->capacity; ++i) {
        out->items[i] = {};
        out->items[i].box = {1, 2, 3, 4};
        out->items[i].score = 0.75f;
    }
    return ESP_VISION_LIBS_OK;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_ocr_recognizer_run(
    esp_vision_libs_model_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_ocr_recognizer_config_t *,
    const esp_vision_libs_ocr_recognize_config_t *, esp_vision_libs_ocr_text_t *out,
    esp_vision_libs_bytes_buffer_t *text)
{
    assert(text->capacity_bytes >= sizeof(kText));
    std::memcpy(text->data, kText, sizeof(kText));
    text->size_bytes = mock.text_size;
    out->text.offset = mock.invalid_text_ref ? sizeof(kText) : mock.text_offset;
    out->text.length = mock.invalid_text_ref ? 2 : mock.text_length;
    out->score = 0.875f;
    return ESP_VISION_LIBS_OK;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_tracker_create(
    esp_vision_libs_context_t context, const esp_vision_libs_tracker_config_t *config,
    esp_vision_libs_tracker_t *out)
{
    ++tracker_create_calls;
    assert(config->algorithm == ESP_VISION_LIBS_TRACKER_NANOTRACK);
    assert(config->template_model.kind == ESP_VISION_LIBS_FILE);
    for (auto asset : {
                &config->search_model, &config->head_model
            }) {
        assert(asset->kind == ESP_VISION_LIBS_MEMORY_BORROW && asset->size_bytes == sizeof(kAsset));
        assert(std::memcmp(asset->data, kAsset, sizeof(kAsset)) == 0);
    }
    *out = new (std::nothrow) esp_vision_libs_tracker;
    if (*out) {
        (*out)->id = tracker_create_calls;
        (*out)->context = context;
        (*out)->borrowed_search = config->search_model.data;
        (*out)->borrowed_head = config->head_model.data;
        live_trackers.push_back(*out);
        ++context->children;
        return ESP_VISION_LIBS_OK;
    }
    return ESP_VISION_LIBS_NO_MEMORY;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_tracker_init(
    esp_vision_libs_tracker_t tracker, const esp_vision_libs_image_view_t *, const esp_vision_libs_rect_t *seed)
{
    ++tracker_init_calls;
    if (tracker->failed) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    const auto status = std::exchange(mock.next_init, ESP_VISION_LIBS_OK);
    if (status == ESP_VISION_LIBS_BACKEND_ERROR) {
        tracker->failed = true;
        return status;
    }
    tracker->initialized = true;
    tracker->seed = *seed;
    tracker->updates = 0;
    return ESP_VISION_LIBS_OK;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_tracker_update(
    esp_vision_libs_tracker_t tracker, const esp_vision_libs_image_view_t *,
    const esp_vision_libs_track_config_t *, esp_vision_libs_track_result_t *out)
{
    ++tracker_update_calls;
    if (tracker->failed) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    const auto status = std::exchange(mock.next_update, ESP_VISION_LIBS_OK);
    if (status == ESP_VISION_LIBS_BACKEND_ERROR) {
        tracker->failed = true;
        return status;
    }
    if (!tracker->initialized) {
        return ESP_VISION_LIBS_NOT_INITIALIZED;
    }
    out->valid = true;
    out->box = tracker->seed;
    out->box.x += tracker->updates++;
    out->score = 0.9f;
    mock.last_tracker = tracker->id;
    return ESP_VISION_LIBS_OK;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_tracker_destroy(esp_vision_libs_tracker_t *handle)
{
    const auto tracker = *handle;
    ++tracker_destroy_calls;
    auto it = std::find(live_trackers.begin(), live_trackers.end(), tracker);
    assert(it != live_trackers.end());
    assert(std::memcmp(tracker->borrowed_search, kAsset, sizeof(kAsset)) == 0);
    assert(std::memcmp(tracker->borrowed_head, kAsset, sizeof(kAsset)) == 0);
    live_trackers.erase(it);
    if (tracker->context) {
        --tracker->context->children;
    }
    delete tracker;
    *handle = nullptr;
    return ESP_VISION_LIBS_OK;
}

int main()
{
    test_ocr_recognition_bytes_ref();
    test_ocr_detection_top_k_and_capacity();
    test_classification_top_k_upper_bound();
    test_raw_tensor_metadata_checked_during_load();
    test_tflite_arena_probe_and_bounded_retry();
    test_tracker_reuses_idle_models_without_reusing_tracking_state();
    std::puts("ESP-VISION Runtime model adapter contract: PASS");
    return 0;
}
