/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <atomic>
#include <cstdio>
#include <initializer_list>

extern const uint8_t model_start[] asm("_binary_pose_model_start");
extern const uint8_t model_end[] asm("_binary_pose_model_end");

#if POSE_TRACE
static int64_t stamps[4];
static std::atomic<unsigned> dispatch[2];

extern "C" void pose_stage(int index)
{
    stamps[index] = esp_timer_get_time();
}

extern "C" void pose_dispatch()
{
    dispatch[xPortGetCoreID()].fetch_add(1, std::memory_order_relaxed);
}
#endif

static void resources(const char *phase)
{
    constexpr auto internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    constexpr auto external = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    printf("HEAP %s internal=%u largest=%u psram=%u largest=%u stack=%u\n", phase,
           unsigned(heap_caps_get_free_size(internal)), unsigned(heap_caps_get_largest_free_block(internal)),
           unsigned(heap_caps_get_free_size(external)), unsigned(heap_caps_get_largest_free_block(external)),
           unsigned(uxTaskGetStackHighWaterMark(nullptr)));
}

struct Result {
    size_t count;
    esp_vision_libs_pose_t poses[5];
    esp_vision_libs_keypoint_t points[85];
};

static bool same(const Result &a, const Result &b)
{
    if (a.count != b.count) {
        return false;
    }
    for (size_t i = 0; i < a.count; ++i) {
        auto &x = a.poses[i].detection;
        auto &y = b.poses[i].detection;
        if (x.box.x != y.box.x || x.box.y != y.box.y || x.box.width != y.box.width || x.box.height != y.box.height ||
                x.score != y.score || x.class_id != y.class_id) {
            return false;
        }
        for (size_t j = 0; j < 17; ++j) {
            auto &p = a.points[i * 17 + j];
            auto &q = b.points[i * 17 + j];
            if (p.x != q.x || p.y != q.y || p.score != q.score || p.valid != q.valid) {
                return false;
            }
        }
    }
    return true;
}

static esp_vision_libs_status_t run(esp_vision_libs_model_t model, uint8_t *pixels, size_t limit, float score)
{
    const esp_vision_libs_image_view_t image{pixels, 153600, 320, 240, 640, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_preprocess_config_t prep{};
    prep.letterbox = true;
    prep.interpolation = ESP_VISION_LIBS_NEAREST;
    prep.pad = {114, 114, 114};
    for (float &channel : prep.std) {
        channel = 255;
    }
    const esp_vision_libs_pose_task_config_t task{ESP_VISION_LIBS_POSE_COCO17, prep, limit};
    const esp_vision_libs_pose_config_t options{score, 0.7f, 0.5f, limit};
    Result reference{};
    for (auto mode : {
                ESP_VISION_LIBS_EXECUTION_SINGLE_CORE, ESP_VISION_LIBS_EXECUTION_AUTO
            }) {
        bool supported = esp_vision_libs_model_supports_execution_mode(ESP_VISION_LIBS_ESPDL, mode);
        printf("MODE requested=%d supported=%d\n", int(mode), int(supported));
        if (!supported && mode == ESP_VISION_LIBS_EXECUTION_AUTO) {
            continue;
        }
        esp_vision_libs_execution_mode_t actual;
        auto status = esp_vision_libs_model_set_execution_mode(model, mode);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
        status = esp_vision_libs_model_get_execution_mode(model, &actual);
        if (status != ESP_VISION_LIBS_OK || actual != mode) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        for (int i = -1; i < POSE_RUNS; ++i) {
            Result result{};
            esp_vision_libs_pose_buffer_t poses{result.poses, limit, 0, 0};
            esp_vision_libs_keypoint_buffer_t points{result.points, limit * 17, 0, 0};
#if POSE_TRACE
            dispatch[0] = dispatch[1] = 0;
#endif
            int64_t start = esp_timer_get_time();
            status = esp_vision_libs_pose_task_run(model, &image, &task, &options, &poses, &points);
            int64_t elapsed = esp_timer_get_time() - start;
            if (status != ESP_VISION_LIBS_OK) {
                return status;
            }
            if (poses.count > limit || points.count != 17 * poses.count) {
                return ESP_VISION_LIBS_BACKEND_ERROR;
            }
            result.count = poses.count;
            for (size_t j = 0; j < poses.count; ++j) {
                if (poses.items[j].keypoints.offset != j * 17 || poses.items[j].keypoints.count != 17) {
                    return ESP_VISION_LIBS_BACKEND_ERROR;
                }
            }
            if (i == -1 && mode == ESP_VISION_LIBS_EXECUTION_SINGLE_CORE) {
                reference = result;
                for (size_t j = 0; j < result.count; ++j) {
                    auto &d = result.poses[j].detection;
                    printf("BOX %u %d %d %d %d %.9g %d", unsigned(limit), int(d.box.x), int(d.box.y),
                           int(d.box.width), int(d.box.height), double(d.score), int(d.class_id));
                    for (size_t k = 0; k < 17; ++k) {
                        auto &p = result.points[j * 17 + k];
                        printf(" %d %d", int(p.x), int(p.y));
                    }
                    printf("\n");
                }
            } else if (!same(reference, result)) {
                printf("MISMATCH mode=%d run=%d\n", int(mode), i);
                return ESP_VISION_LIBS_BACKEND_ERROR;
            }
            printf("POSE %u %d %d %u %lld", unsigned(limit), int(actual), i, unsigned(poses.count), (long long)elapsed);
#if POSE_TRACE
            printf(" %lld %lld %lld %u %u", (long long)(stamps[1] - stamps[0]), (long long)(stamps[2] - stamps[1]),
                   (long long)(stamps[3] - stamps[2]), dispatch[0].load(), dispatch[1].load());
#endif
            printf("\n");
        }
        resources("mode");
    }
    return ESP_VISION_LIBS_OK;
}

extern "C" void app_main()
{
    printf("BEGIN pose trace=%d core=%d runs=%d\n", POSE_TRACE, xPortGetCoreID(), POSE_RUNS);
    resources("before");
    esp_vision_libs_context_config_t cfg{};
    cfg.workspace_psram_bytes = 1024 * 1024;
    cfg.persistent_internal_limit = 256 * 1024;
    cfg.total_peak_internal_limit = 512 * 1024;
    cfg.persistent_psram_limit = 16 * 1024 * 1024;
    cfg.total_peak_psram_limit = 18 * 1024 * 1024;
    esp_vision_libs_context_t ctx = nullptr;
    esp_vision_libs_model_t model = nullptr;
    esp_vision_libs_model_config_t config{};
    config.backend = ESP_VISION_LIBS_ESPDL;
    config.weights = {ESP_VISION_LIBS_MEMORY_COPY, nullptr, model_start, size_t(model_end - model_start)};
    config.arena_limit_bytes = 16 * 1024 * 1024;
    auto *pixels = static_cast<uint8_t *>(heap_caps_calloc(1, 153600, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    auto status = pixels ? esp_vision_libs_context_create(&cfg, &ctx) : ESP_VISION_LIBS_NO_MEMORY;
    if (status == ESP_VISION_LIBS_OK) {
        status = esp_vision_libs_model_load(ctx, &config, &model);
    }
    resources("loaded");
    if (status == ESP_VISION_LIBS_OK) {
        status = run(model, pixels, 5, 0.35f);
    }
    // Low thresholds exercise result marshalling on synthetic pixels, not detection accuracy.
    for (size_t i = 0; i < 153600 && pixels; ++i) {
        pixels[i] = uint8_t(i);
    }
    if (status == ESP_VISION_LIBS_OK) {
        status = run(model, pixels, 1, 0);
    }
    if (status == ESP_VISION_LIBS_OK) {
        status = run(model, pixels, 3, 0);
    }
    heap_caps_free(pixels);
    auto unload = model ? esp_vision_libs_model_unload(&model) : ESP_VISION_LIBS_OK;
    auto destroy = ctx && !model ? esp_vision_libs_context_destroy(&ctx) : ESP_VISION_LIBS_OK;
    resources("after");
    printf("END pose run=%d unload=%d destroy=%d\n", int(status), int(unload), int(destroy));
    printf("%s\n", status || unload || destroy ? "POSE_FAIL" : "POSE_PASS");
}
