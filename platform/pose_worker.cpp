/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */

#include "pose_worker.h"
#if ESP_VISION_POSE_WORKER
#include <atomic>
#include <cstring>
#include "camera.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"

static TaskHandle_t worker;
static std::atomic<esp_vision_pose_job_t *> pending{nullptr};

static void run_pose(void *)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        auto *job = pending.load(std::memory_order_acquire);
        if (job) {
            job->status = esp_vision_libs_pose_task_run(job->model, &job->image, &job->config,
                                                        &job->options, &job->poses, &job->points);
            pending.store(nullptr, std::memory_order_release);
        }
    }
}

esp_vision_libs_status_t esp_vision_pose_start(esp_vision_pose_job_t *job, uint8_t **storage, size_t *capacity)
{
    // Only the pinned VM task may submit. No MicroPython objects cross the task boundary.
    if (!esp_vision_camera_is_vm_task() || esp_vision_pose_pending()) {
        return ESP_VISION_LIBS_BUSY;
    }
    const size_t count = job->options.max_results;
    constexpr size_t per_pose = sizeof(esp_vision_libs_pose_t) + 17 * sizeof(esp_vision_libs_keypoint_t);
    if (count > (SIZE_MAX - job->image.size_bytes) / per_pose) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    constexpr auto caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    const size_t bytes = count * per_pose + job->image.size_bytes;
    if (bytes > *capacity) {
        if (bytes - *capacity > heap_caps_get_free_size(caps)) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        auto *next = static_cast<uint8_t *>(heap_caps_realloc(*storage, bytes, caps));
        if (!next) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        *storage = next;
        *capacity = bytes;
    }
    if (!worker && xTaskCreatePinnedToCoreWithCaps(run_pose, "ev_pose", 16384, nullptr, 2, &worker,
                                                   1 - xPortGetCoreID(), caps) != pdPASS) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    auto *poses = reinterpret_cast<esp_vision_libs_pose_t *>(*storage);
    auto *points = reinterpret_cast<esp_vision_libs_keypoint_t *>(poses + count);
    auto *pixels = *storage + count * per_pose;
    job->poses = {poses, count, 0, 0};
    job->points = {points, count * 17, 0, 0};
    std::memcpy(pixels, job->image.data, job->image.size_bytes);
    job->image.data = pixels;
    pending.store(job, std::memory_order_release);
    xTaskNotifyGive(worker);
    return ESP_VISION_LIBS_OK;
}

bool esp_vision_pose_pending()
{
    return pending.load(std::memory_order_acquire) != nullptr;
}

void esp_vision_pose_wait_tick()
{
    vTaskDelay(1);
}
#endif
