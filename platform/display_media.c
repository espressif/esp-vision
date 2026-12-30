/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "display_media.h"

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "soc/soc_caps.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define DISPLAY_MEDIA_MAX_FRAMES 32U
#define DISPLAY_MEDIA_MAX_LEASES 1024U
#define DISPLAY_MEDIA_MAX_ALIGNMENT 4096U
#define DISPLAY_MEDIA_WAIT_SLICE_MS 50U
#define DISPLAY_MEDIA_WORKER_NAME "evl_media"

typedef enum {
    DISPLAY_MEDIA_SLOT_FREE = 0,
    DISPLAY_MEDIA_SLOT_WRITER,
    DISPLAY_MEDIA_SLOT_SEALED,
    DISPLAY_MEDIA_SLOT_RETIRED,
} display_media_slot_state_t;

typedef struct {
    uint8_t *data;
    uint64_t generation;
    uint32_t references;
    display_media_slot_state_t state;
} display_media_media_slot_t;

typedef struct {
    uint64_t generation;
    uint32_t slot_index;
    bool active;
    bool retired;
} display_media_media_lease_record_t;

struct esp_vision_display_media_frame_pool {
    SemaphoreHandle_t mutex;
    SemaphoreHandle_t available;
    esp_vision_display_media_frame_pool_config_t config;
    display_media_media_slot_t *slots;
    display_media_media_lease_record_t *leases;
    uint8_t *storage;
    size_t row_bytes;
    size_t stride_bytes;
    size_t frame_bytes;
    size_t frame_span_bytes;
    size_t storage_bytes;
    uint32_t active_leases;
    uint32_t active_slots;
};

typedef enum {
    DISPLAY_MEDIA_JOB_IDLE = 0,
    DISPLAY_MEDIA_JOB_QUEUED,
    DISPLAY_MEDIA_JOB_PRESENTING,
    DISPLAY_MEDIA_JOB_COMPLETE,
    DISPLAY_MEDIA_JOB_QUARANTINED,
    DISPLAY_MEDIA_JOB_RECOVERY_QUEUED,
    DISPLAY_MEDIA_JOB_RECOVERING,
    DISPLAY_MEDIA_JOB_RECOVERED,
} display_media_job_state_t;

struct esp_vision_display_media_executor {
    SemaphoreHandle_t mutex;
    SemaphoreHandle_t wake;
    SemaphoreHandle_t state_changed;
    SemaphoreHandle_t exited;
    TaskHandle_t worker;
    StaticTask_t *worker_tcb;
    StackType_t *worker_stack;
    esp_vision_display_media_executor_config_t config;
    int32_t configured_core;
    int32_t observed_core;
    uint32_t stack_bytes;
    uint32_t priority;
    bool stopping;
    bool stopped;
    bool startup_complete;
    uint64_t last_ticket;
    uint64_t last_recovery_id;
    display_media_job_state_t job_state;
    esp_vision_display_media_ticket_t ticket;
    esp_vision_display_media_recovery_id_t recovery_id;
    esp_vision_display_media_frame_lease_t lease;
    esp_vision_libs_status_t present_status;
    bool present_done;
    bool present_quiescent;
    bool currently_quiescent;
    esp_vision_libs_status_t recovery_status;
    bool recovery_done;
    bool recovery_quiescent;
};

static bool is_power_of_two(size_t value)
{
    return value && !(value & (value - 1U));
}

static bool add_overflow_size(size_t a, size_t b, size_t *out)
{
    if (a > SIZE_MAX - b) {
        return true;
    }
    *out = a + b;
    return false;
}

static bool multiply_overflow_size(size_t a, size_t b, size_t *out)
{
    if (b && a > SIZE_MAX / b) {
        return true;
    }
    *out = a * b;
    return false;
}

static bool align_up_size(size_t value, size_t alignment, size_t *out)
{
    size_t remainder = value & (alignment - 1U);
    return remainder ? !add_overflow_size(value, alignment - remainder, out) : (*out = value, true);
}

static bool pixel_row_bytes(esp_vision_libs_pixel_format_t format, uint32_t width, size_t *out)
{
    size_t bytes_per_pixel;
    switch (format) {
    case ESP_VISION_LIBS_GRAY1:
        /* Match the native image bridge's 32-bit little-endian row words. */
        *out = (((size_t)width + 31U) / 32U) * 4U;
        return true;
    case ESP_VISION_LIBS_GRAY8:
    case ESP_VISION_LIBS_BAYER_BGGR8:
    case ESP_VISION_LIBS_BAYER_GBRG8:
    case ESP_VISION_LIBS_BAYER_GRBG8:
    case ESP_VISION_LIBS_BAYER_RGGB8:
        bytes_per_pixel = 1;
        break;
    case ESP_VISION_LIBS_RGB565_LE:
        bytes_per_pixel = 2;
        break;
    case ESP_VISION_LIBS_YUYV422:
    case ESP_VISION_LIBS_YVYU422:
        if (width & 1U) {
            return false;
        }
        bytes_per_pixel = 2;
        break;
    case ESP_VISION_LIBS_RGB888:
        bytes_per_pixel = 3;
        break;
    default:
        return false;
    }
    return !multiply_overflow_size((size_t)width, bytes_per_pixel, out);
}

static bool frame_lease_is_empty(const esp_vision_display_media_frame_lease_t *lease)
{
    return lease && !lease->pool && !lease->slot_index && !lease->lease_index &&
           !lease->slot_generation && !lease->lease_generation;
}

static void frame_lease_clear(esp_vision_display_media_frame_lease_t *lease)
{
    if (lease) {
        *lease = (esp_vision_display_media_frame_lease_t) {
            0
        };
    }
}

static bool media_pool_lock(esp_vision_display_media_frame_pool_t pool)
{
    return pool && pool->mutex && xSemaphoreTake(pool->mutex, portMAX_DELAY) == pdTRUE;
}

static void media_pool_unlock(esp_vision_display_media_frame_pool_t pool)
{
    xSemaphoreGive(pool->mutex);
}

static bool validate_lease_locked(const esp_vision_display_media_frame_lease_t *token,
                                  display_media_media_slot_t **slot_out,
                                  display_media_media_lease_record_t **record_out)
{
    if (!token || !token->pool || token->slot_index >= token->pool->config.frame_count ||
            token->lease_index >= token->pool->config.max_leases || !token->slot_generation || !token->lease_generation) {
        return false;
    }
    esp_vision_display_media_frame_pool_t pool = token->pool;
    display_media_media_slot_t *slot = &pool->slots[token->slot_index];
    display_media_media_lease_record_t *record = &pool->leases[token->lease_index];
    if (!record->active || record->generation != token->lease_generation ||
            record->slot_index != token->slot_index || slot->generation != token->slot_generation ||
            slot->state == DISPLAY_MEDIA_SLOT_FREE || slot->state == DISPLAY_MEDIA_SLOT_RETIRED || !slot->references) {
        return false;
    }
    if (slot_out) {
        *slot_out = slot;
    }
    if (record_out) {
        *record_out = record;
    }
    return true;
}

static bool allocate_lease_locked(esp_vision_display_media_frame_pool_t pool, uint32_t slot_index,
                                  esp_vision_display_media_frame_lease_t *out)
{
    for (uint32_t i = 0; i < pool->config.max_leases; ++i) {
        display_media_media_lease_record_t *record = &pool->leases[i];
        if (record->active || record->retired) {
            continue;
        }
        if (record->generation == UINT64_MAX) {
            record->retired = true;
            continue;
        }
        ++record->generation;
        record->slot_index = slot_index;
        record->active = true;
        ++pool->slots[slot_index].references;
        ++pool->active_leases;
        *out = (esp_vision_display_media_frame_lease_t) {
            .pool = pool,
            .slot_index = slot_index,
            .lease_index = i,
            .slot_generation = pool->slots[slot_index].generation,
            .lease_generation = record->generation,
        };
        return true;
    }
    return false;
}

static bool has_lease_record_capacity_locked(esp_vision_display_media_frame_pool_t pool)
{
    for (uint32_t i = 0; i < pool->config.max_leases; ++i) {
        const display_media_media_lease_record_t *record = &pool->leases[i];
        if (!record->retired && record->generation < UINT64_MAX) {
            return true;
        }
    }
    return false;
}

static void release_lease_locked(esp_vision_display_media_frame_pool_t pool,
                                 esp_vision_display_media_frame_lease_t *token,
                                 display_media_media_slot_t *slot,
                                 display_media_media_lease_record_t *record)
{
    record->active = false;
    if (slot->references) {
        --slot->references;
    }
    if (pool->active_leases) {
        --pool->active_leases;
    }
    if (!slot->references) {
        if (slot->state != DISPLAY_MEDIA_SLOT_RETIRED) {
            slot->state = DISPLAY_MEDIA_SLOT_FREE;
        }
        if (pool->active_slots) {
            --pool->active_slots;
        }
    } else {
        slot->state = DISPLAY_MEDIA_SLOT_SEALED;
    }
    /* Wake acquire waiters for both newly freed slots and newly freed lease
     * records; a rescanning waiter tolerates surplus signals. */
    xSemaphoreGive(pool->available);
    frame_lease_clear(token);
}

static void free_frame_pool(esp_vision_display_media_frame_pool_t pool)
{
    if (!pool) {
        return;
    }
    if (pool->storage) {
        heap_caps_free(pool->storage);
    }
    if (pool->slots) {
        free(pool->slots);
    }
    if (pool->leases) {
        free(pool->leases);
    }
    if (pool->available) {
        vSemaphoreDelete(pool->available);
    }
    if (pool->mutex) {
        vSemaphoreDelete(pool->mutex);
    }
    free(pool);
}

esp_vision_libs_status_t esp_vision_display_media_frame_pool_create(
    const esp_vision_display_media_frame_pool_config_t *config,
    esp_vision_display_media_frame_pool_t *out)
{
    if (!out) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (!config) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config->size < sizeof(*config) || config->version != ESP_VISION_DISPLAY_MEDIA_API_VERSION ||
            !config->frame_count || config->frame_count > DISPLAY_MEDIA_MAX_FRAMES ||
            !config->max_leases || config->max_leases > DISPLAY_MEDIA_MAX_LEASES ||
            config->max_leases < config->frame_count || !config->width || !config->height ||
            config->width > 32767U || config->height > 32767U ||
            (config->memory != ESP_VISION_DISPLAY_MEDIA_MEMORY_INTERNAL && config->memory != ESP_VISION_DISPLAY_MEDIA_MEMORY_PSRAM)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const size_t row_alignment = config->row_alignment ? config->row_alignment : 16U;
    const size_t buffer_alignment = config->buffer_alignment ? config->buffer_alignment : 16U;
    if (!is_power_of_two(row_alignment) || !is_power_of_two(buffer_alignment) ||
            row_alignment > DISPLAY_MEDIA_MAX_ALIGNMENT || buffer_alignment > DISPLAY_MEDIA_MAX_ALIGNMENT) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    size_t row_bytes = 0;
    if ((config->format == ESP_VISION_LIBS_YUYV422 || config->format == ESP_VISION_LIBS_YVYU422) &&
            (config->width & 1U)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!pixel_row_bytes(config->format, config->width, &row_bytes)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    size_t stride = config->stride_bytes;
    if (!stride) {
        if (!align_up_size(row_bytes, row_alignment, &stride)) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    } else if (stride < row_bytes || (stride & (row_alignment - 1U))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    size_t frame_bytes = 0;
    size_t frame_span = 0;
    size_t storage_bytes = 0;
    const size_t slot_alignment = buffer_alignment < 16U ? 16U : buffer_alignment;
    if (multiply_overflow_size(stride, config->height, &frame_bytes) ||
            !align_up_size(frame_bytes, slot_alignment, &frame_span) ||
            multiply_overflow_size(frame_span, config->frame_count, &storage_bytes) || !storage_bytes) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }

    esp_vision_display_media_frame_pool_t pool = calloc(1, sizeof(*pool));
    if (!pool) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    pool->config = *config;
    pool->config.row_alignment = row_alignment;
    pool->config.buffer_alignment = buffer_alignment;
    pool->row_bytes = row_bytes;
    pool->stride_bytes = stride;
    pool->frame_bytes = frame_bytes;
    pool->frame_span_bytes = frame_span;
    pool->storage_bytes = storage_bytes;
    pool->slots = calloc(config->frame_count, sizeof(*pool->slots));
    pool->leases = calloc(config->max_leases, sizeof(*pool->leases));
    pool->mutex = xSemaphoreCreateMutex();
    pool->available = xSemaphoreCreateCounting(config->max_leases, 0);
    uint32_t caps = MALLOC_CAP_8BIT;
    caps |= config->memory == ESP_VISION_DISPLAY_MEDIA_MEMORY_INTERNAL ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM;
    if (config->dma_capable) {
        caps |= MALLOC_CAP_DMA;
    }
    pool->storage = heap_caps_aligned_alloc(slot_alignment, storage_bytes, caps);
    if (!pool->slots || !pool->leases || !pool->mutex || !pool->available || !pool->storage) {
        free_frame_pool(pool);
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    for (uint32_t i = 0; i < config->frame_count; ++i) {
        pool->slots[i].data = pool->storage + ((size_t)i * frame_span);
        pool->slots[i].state = DISPLAY_MEDIA_SLOT_FREE;
    }
    *out = pool;
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_display_media_frame_pool_get_info(
    esp_vision_display_media_frame_pool_t pool,
    esp_vision_display_media_frame_pool_info_t *out)
{
    if (!pool || !out) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = (esp_vision_display_media_frame_pool_info_t) {
        0
    };
    if (!media_pool_lock(pool)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    *out = (esp_vision_display_media_frame_pool_info_t) {
        .width = pool->config.width,
        .height = pool->config.height,
        .frame_count = pool->config.frame_count,
        .active_leases = pool->active_leases,
        .stride_bytes = pool->stride_bytes,
        .frame_storage_bytes = pool->storage_bytes,
        .format = pool->config.format,
        .memory = pool->config.memory,
        .dma_capable = pool->config.dma_capable,
    };
    media_pool_unlock(pool);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_display_media_frame_pool_acquire(
    esp_vision_display_media_frame_pool_t pool,
    uint32_t timeout_ms,
    esp_vision_display_media_frame_lease_t *out)
{
    if (!pool || !out || !frame_lease_is_empty(out)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const int64_t start_us = esp_timer_get_time();
    for (;;) {
        if (!media_pool_lock(pool)) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        const bool lease_capacity = has_lease_record_capacity_locked(pool);
        bool generation_space = false;
        for (uint32_t i = 0; i < pool->config.frame_count; ++i) {
            display_media_media_slot_t *slot = &pool->slots[i];
            if (slot->state != DISPLAY_MEDIA_SLOT_FREE || slot->references) {
                if (slot->state != DISPLAY_MEDIA_SLOT_RETIRED) {
                    generation_space = true;
                }
                continue;
            }
            if (slot->generation == UINT64_MAX) {
                slot->state = DISPLAY_MEDIA_SLOT_RETIRED;
                continue;
            }
            generation_space = true;
            ++slot->generation;
            slot->state = DISPLAY_MEDIA_SLOT_WRITER;
            if (!allocate_lease_locked(pool, i, out)) {
                slot->state = DISPLAY_MEDIA_SLOT_FREE;
                continue;
            }
            ++pool->active_slots;
            media_pool_unlock(pool);
            return ESP_VISION_LIBS_OK;
        }
        media_pool_unlock(pool);
        if (!generation_space || !lease_capacity) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        if (!timeout_ms) {
            return ESP_VISION_LIBS_BUSY;
        }
        TickType_t wait_ticks = portMAX_DELAY;
        if (timeout_ms != ESP_VISION_DISPLAY_MEDIA_WAIT_FOREVER) {
            const uint64_t elapsed_ms = (uint64_t)(esp_timer_get_time() - start_us) / 1000U;
            if (elapsed_ms >= timeout_ms) {
                return ESP_VISION_LIBS_BUSY;
            }
            uint64_t remaining = timeout_ms - elapsed_ms;
            if (remaining > DISPLAY_MEDIA_WAIT_SLICE_MS) {
                remaining = DISPLAY_MEDIA_WAIT_SLICE_MS;
            }
            wait_ticks = pdMS_TO_TICKS((uint32_t)remaining);
            if (!wait_ticks) {
                wait_ticks = 1;
            }
        }
        xSemaphoreTake(pool->available, wait_ticks);
    }
}

esp_vision_libs_status_t esp_vision_display_media_frame_lease_get_buffer(
    esp_vision_display_media_frame_lease_t *lease,
    esp_vision_libs_image_buffer_t *out)
{
    if (!lease || !out || !lease->pool) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = (esp_vision_libs_image_buffer_t) {
        0
    };
    esp_vision_display_media_frame_pool_t pool = lease->pool;
    if (!media_pool_lock(pool)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    display_media_media_slot_t *slot = NULL;
    if (!validate_lease_locked(lease, &slot, NULL) || slot->state != DISPLAY_MEDIA_SLOT_WRITER || slot->references != 1U) {
        media_pool_unlock(pool);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = (esp_vision_libs_image_buffer_t) {
        .data = slot->data,
        .capacity_bytes = pool->frame_span_bytes,
        .width = pool->config.width,
        .height = pool->config.height,
        .stride_bytes = pool->stride_bytes,
        .format = pool->config.format,
    };
    media_pool_unlock(pool);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_display_media_frame_lease_seal(esp_vision_display_media_frame_lease_t *lease)
{
    if (!lease || !lease->pool) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_display_media_frame_pool_t pool = lease->pool;
    if (!media_pool_lock(pool)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    display_media_media_slot_t *slot = NULL;
    if (!validate_lease_locked(lease, &slot, NULL) || slot->state != DISPLAY_MEDIA_SLOT_WRITER || slot->references != 1U) {
        media_pool_unlock(pool);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    slot->state = DISPLAY_MEDIA_SLOT_SEALED;
    media_pool_unlock(pool);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_display_media_frame_lease_retain(
    const esp_vision_display_media_frame_lease_t *lease,
    esp_vision_display_media_frame_lease_t *out)
{
    if (!lease || !lease->pool || !out || !frame_lease_is_empty(out)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_display_media_frame_pool_t pool = lease->pool;
    if (!media_pool_lock(pool)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    display_media_media_slot_t *slot = NULL;
    if (!validate_lease_locked(lease, &slot, NULL) || slot->state != DISPLAY_MEDIA_SLOT_SEALED) {
        media_pool_unlock(pool);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (slot->references >= pool->config.max_leases || !allocate_lease_locked(pool, lease->slot_index, out)) {
        media_pool_unlock(pool);
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    media_pool_unlock(pool);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_display_media_frame_lease_get_view(
    const esp_vision_display_media_frame_lease_t *lease,
    esp_vision_libs_image_view_t *out)
{
    if (!lease || !lease->pool || !out) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = (esp_vision_libs_image_view_t) {
        0
    };
    esp_vision_display_media_frame_pool_t pool = lease->pool;
    if (!media_pool_lock(pool)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    display_media_media_slot_t *slot = NULL;
    if (!validate_lease_locked(lease, &slot, NULL) || slot->state != DISPLAY_MEDIA_SLOT_SEALED) {
        media_pool_unlock(pool);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = (esp_vision_libs_image_view_t) {
        .data = slot->data,
        .size_bytes = pool->frame_bytes,
        .width = pool->config.width,
        .height = pool->config.height,
        .stride_bytes = pool->stride_bytes,
        .format = pool->config.format,
    };
    media_pool_unlock(pool);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_display_media_frame_lease_release(esp_vision_display_media_frame_lease_t *lease)
{
    if (!lease || !lease->pool) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_display_media_frame_pool_t pool = lease->pool;
    if (!media_pool_lock(pool)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    display_media_media_slot_t *slot = NULL;
    display_media_media_lease_record_t *record = NULL;
    if (!validate_lease_locked(lease, &slot, &record)) {
        media_pool_unlock(pool);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    release_lease_locked(pool, lease, slot, record);
    media_pool_unlock(pool);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_display_media_frame_pool_destroy(esp_vision_display_media_frame_pool_t pool)
{
    if (!pool) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!media_pool_lock(pool)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (pool->active_leases) {
        media_pool_unlock(pool);
        return ESP_VISION_LIBS_BUSY;
    }
    media_pool_unlock(pool);
    free_frame_pool(pool);
    return ESP_VISION_LIBS_OK;
}

static bool media_executor_lock(esp_vision_display_media_executor_t executor)
{
    return executor && executor->mutex && xSemaphoreTake(executor->mutex, portMAX_DELAY) == pdTRUE;
}

static void media_executor_unlock(esp_vision_display_media_executor_t executor)
{
    xSemaphoreGive(executor->mutex);
}

static void signal_state_changed(esp_vision_display_media_executor_t executor)
{
    xSemaphoreGive(executor->state_changed);
}

static bool media_executor_frame_buffer(const esp_vision_display_media_frame_lease_t *lease,
                                        esp_vision_libs_image_buffer_t *out)
{
    if (!lease || !lease->pool || !out) {
        return false;
    }
    esp_vision_display_media_frame_pool_t pool = lease->pool;
    if (!media_pool_lock(pool)) {
        return false;
    }
    display_media_media_slot_t *slot = NULL;
    const bool valid = validate_lease_locked(lease, &slot, NULL) && slot->state == DISPLAY_MEDIA_SLOT_SEALED &&
                       slot->references == 1U;
    if (valid) {
        *out = (esp_vision_libs_image_buffer_t) {
            .data = slot->data,
            .capacity_bytes = pool->frame_span_bytes,
            .width = pool->config.width,
            .height = pool->config.height,
            .stride_bytes = pool->stride_bytes,
            .format = pool->config.format,
        };
    }
    media_pool_unlock(pool);
    return valid;
}

static void media_worker(void *argument)
{
    esp_vision_display_media_executor_t executor = argument;
    if (media_executor_lock(executor)) {
        executor->observed_core = xPortGetCoreID();
        executor->startup_complete = true;
        media_executor_unlock(executor);
        signal_state_changed(executor);
    }
    for (;;) {
        xSemaphoreTake(executor->wake, portMAX_DELAY);
        if (!media_executor_lock(executor)) {
            continue;
        }
        if (executor->stopping && executor->job_state == DISPLAY_MEDIA_JOB_IDLE) {
            executor->stopped = true;
            media_executor_unlock(executor);
            signal_state_changed(executor);
            xSemaphoreGive(executor->exited);
            /* The static task's owner deletes its caller-owned stack and TCB. */
            vTaskSuspend(NULL);
        }

        const bool presenting = executor->job_state == DISPLAY_MEDIA_JOB_QUEUED;
        const bool recovering = executor->job_state == DISPLAY_MEDIA_JOB_RECOVERY_QUEUED;
        if (!presenting && !recovering) {
            media_executor_unlock(executor);
            continue;
        }
        const esp_vision_display_media_ticket_t ticket = executor->ticket;
        const esp_vision_display_media_recovery_id_t recovery_id = executor->recovery_id;
        const esp_vision_display_media_frame_lease_t lease = executor->lease;
        const esp_vision_display_media_present_fn present = executor->config.present;
        const esp_vision_display_media_recover_fn recover = executor->config.recover;
        void *const context = executor->config.context;
        executor->job_state = presenting ? DISPLAY_MEDIA_JOB_PRESENTING : DISPLAY_MEDIA_JOB_RECOVERING;
        executor->observed_core = xPortGetCoreID();
        media_executor_unlock(executor);

        esp_vision_libs_status_t result = ESP_VISION_LIBS_BACKEND_ERROR;
        bool quiescent = false; /* Fail closed if a callback violates its contract. */
        esp_vision_libs_image_buffer_t frame = {0};
        if (!media_executor_frame_buffer(&lease, &frame)) {
            result = ESP_VISION_LIBS_INVALID_ARGUMENT;
            /* A failed present has not handed memory to the driver. A failed
             * recovery, however, has not proven that the earlier DMA stopped. */
            quiescent = !recovering;
        } else if (presenting) {
            result = present ? present(context, &frame, &quiescent) : ESP_VISION_LIBS_NOT_INITIALIZED;
        } else if (recovering) {
            result = recover ? recover(context, &frame, &quiescent) : ESP_VISION_LIBS_UNSUPPORTED;
        }

        if (media_executor_lock(executor)) {
            executor->observed_core = xPortGetCoreID();
            if (executor->ticket == ticket) {
                executor->currently_quiescent = quiescent;
                if (presenting && executor->job_state == DISPLAY_MEDIA_JOB_PRESENTING) {
                    executor->present_status = result;
                    executor->present_done = true;
                    executor->present_quiescent = quiescent;
                    executor->job_state = quiescent ? DISPLAY_MEDIA_JOB_COMPLETE : DISPLAY_MEDIA_JOB_QUARANTINED;
                } else if (recovering && executor->job_state == DISPLAY_MEDIA_JOB_RECOVERING &&
                           executor->recovery_id == recovery_id) {
                    /* Recovery reports its own result; never replace the
                     * original presentation status. */
                    executor->recovery_status = result;
                    executor->recovery_done = true;
                    executor->recovery_quiescent = quiescent;
                    executor->job_state = quiescent ? DISPLAY_MEDIA_JOB_RECOVERED : DISPLAY_MEDIA_JOB_QUARANTINED;
                }
            }
            media_executor_unlock(executor);
        }
        signal_state_changed(executor);
    }
}

static void media_executor_free_sync(esp_vision_display_media_executor_t executor)
{
    if (executor->state_changed) {
        vSemaphoreDelete(executor->state_changed);
    }
    if (executor->wake) {
        vSemaphoreDelete(executor->wake);
    }
    if (executor->exited) {
        vSemaphoreDelete(executor->exited);
    }
    if (executor->mutex) {
        vSemaphoreDelete(executor->mutex);
    }
    if (executor->worker_stack) {
        heap_caps_free(executor->worker_stack);
    }
    if (executor->worker_tcb) {
        heap_caps_free(executor->worker_tcb);
    }
    free(executor);
}

static void media_executor_stop_and_join(esp_vision_display_media_executor_t executor);

static bool media_core_is_valid(int32_t core_id)
{
#ifdef CONFIG_FREERTOS_NUMBER_OF_CORES
    return core_id >= 0 && core_id < CONFIG_FREERTOS_NUMBER_OF_CORES;
#else
    return core_id == 0;
#endif
}

static esp_vision_display_media_executor_t media_executor_create_internal(
    const esp_vision_display_media_executor_config_t *config,
    esp_vision_libs_status_t *status)
{
    if (!config || config->size < sizeof(*config) || config->version != ESP_VISION_DISPLAY_MEDIA_API_VERSION ||
            !config->present || !media_core_is_valid(config->core_id)) {
        *status = ESP_VISION_LIBS_INVALID_ARGUMENT;
        return NULL;
    }
    uint32_t stack_bytes = config->task_stack_bytes ? config->task_stack_bytes : ESP_VISION_DISPLAY_MEDIA_DEFAULT_STACK_BYTES;
    uint32_t priority = config->task_priority ? config->task_priority : (uint32_t)tskIDLE_PRIORITY + 1U;
    if (stack_bytes < ESP_VISION_DISPLAY_MEDIA_MIN_STACK_BYTES || stack_bytes > ESP_VISION_DISPLAY_MEDIA_MAX_STACK_BYTES ||
            priority >= configMAX_PRIORITIES || priority == tskIDLE_PRIORITY) {
        *status = ESP_VISION_LIBS_INVALID_ARGUMENT;
        return NULL;
    }
    esp_vision_display_media_executor_t executor = calloc(1, sizeof(*executor));
    if (!executor) {
        *status = ESP_VISION_LIBS_NO_MEMORY;
        return NULL;
    }
    executor->config = *config;
    executor->configured_core = config->core_id;
    executor->observed_core = -1;
    executor->stack_bytes = stack_bytes;
    executor->priority = priority;
    executor->job_state = DISPLAY_MEDIA_JOB_IDLE;
    executor->mutex = xSemaphoreCreateMutex();
    executor->wake = xSemaphoreCreateBinary();
    executor->state_changed = xSemaphoreCreateBinary();
    executor->exited = xSemaphoreCreateBinary();
    if (!executor->mutex || !executor->wake || !executor->state_changed || !executor->exited) {
        media_executor_free_sync(executor);
        *status = ESP_VISION_LIBS_NO_MEMORY;
        return NULL;
    }
    UBaseType_t stack_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
#if SOC_SIMD_INSTRUCTION_SUPPORTED
    /* P4 SIMD stack accesses require internal DMA memory, not RTC/TCM. */
    stack_caps |= MALLOC_CAP_DMA;
#endif
    size_t worker_stack_allocation_bytes = 0;
    if (!align_up_size(stack_bytes, 16U, &worker_stack_allocation_bytes)) {
        media_executor_free_sync(executor);
        *status = ESP_VISION_LIBS_INVALID_ARGUMENT;
        return NULL;
    }
    executor->worker_stack = heap_caps_aligned_alloc(16, worker_stack_allocation_bytes, stack_caps);
    executor->worker_tcb = heap_caps_calloc(1, sizeof(*executor->worker_tcb), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!executor->worker_stack || !executor->worker_tcb) {
        media_executor_free_sync(executor);
        *status = ESP_VISION_LIBS_NO_MEMORY;
        return NULL;
    }
    executor->worker = xTaskCreateStaticPinnedToCore(media_worker, DISPLAY_MEDIA_WORKER_NAME, stack_bytes, executor,
                                                     priority, executor->worker_stack, executor->worker_tcb,
                                                     config->core_id);
    if (!executor->worker) {
        media_executor_free_sync(executor);
        *status = ESP_VISION_LIBS_NO_MEMORY;
        return NULL;
    }
    /* A successful create means the worker has run at least once, so queried
     * core information reflects observed execution rather than affinity. */
    for (;;) {
        if (!media_executor_lock(executor)) {
            media_executor_stop_and_join(executor);
            *status = ESP_VISION_LIBS_BACKEND_ERROR;
            return NULL;
        }
        const bool ready = executor->startup_complete;
        media_executor_unlock(executor);
        if (ready) {
            break;
        }
        xSemaphoreTake(executor->state_changed, portMAX_DELAY);
    }
    *status = ESP_VISION_LIBS_OK;
    return executor;
}

esp_vision_libs_status_t esp_vision_display_media_executor_create(
    const esp_vision_display_media_executor_config_t *config,
    esp_vision_display_media_executor_t *out)
{
    if (!out) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (!config) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status;
    *out = media_executor_create_internal(config, &status);
    return status;
}

esp_vision_libs_status_t esp_vision_display_media_executor_submit(
    esp_vision_display_media_executor_t executor,
    esp_vision_display_media_frame_lease_t *lease,
    esp_vision_display_media_ticket_t *out_ticket)
{
    if (!executor || !lease || !lease->pool || !out_ticket) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out_ticket = 0;
    if (!media_executor_lock(executor)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (executor->stopping || executor->stopped) {
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_BUSY;
    }
    if (executor->job_state != DISPLAY_MEDIA_JOB_IDLE) {
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_BUSY;
    }
    if (executor->last_ticket == UINT64_MAX) {
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_BUSY;
    }
    esp_vision_display_media_frame_pool_t pool = lease->pool;
    if (!media_pool_lock(pool)) {
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    display_media_media_slot_t *slot = NULL;
    if (!validate_lease_locked(lease, &slot, NULL) || slot->state != DISPLAY_MEDIA_SLOT_SEALED || slot->references != 1U) {
        media_pool_unlock(pool);
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    media_pool_unlock(pool);
    executor->ticket = ++executor->last_ticket;
    executor->lease = *lease;
    executor->present_status = ESP_VISION_LIBS_NOT_INITIALIZED;
    executor->present_done = false;
    executor->present_quiescent = false;
    executor->currently_quiescent = false;
    executor->recovery_status = ESP_VISION_LIBS_NOT_INITIALIZED;
    executor->recovery_done = false;
    executor->recovery_quiescent = false;
    executor->recovery_id = 0;
    executor->job_state = DISPLAY_MEDIA_JOB_QUEUED;
    *out_ticket = executor->ticket;
    frame_lease_clear(lease);
    media_executor_unlock(executor);
    xSemaphoreGive(executor->wake);
    return ESP_VISION_LIBS_OK;
}

static esp_vision_libs_status_t wait_for_state_change(esp_vision_display_media_executor_t executor,
                                                      int64_t start_us,
                                                      uint32_t timeout_ms)
{
    TickType_t wait_ticks;
    if (timeout_ms == ESP_VISION_DISPLAY_MEDIA_WAIT_FOREVER) {
        wait_ticks = pdMS_TO_TICKS(DISPLAY_MEDIA_WAIT_SLICE_MS);
    } else {
        const uint64_t elapsed_ms = (uint64_t)(esp_timer_get_time() - start_us) / 1000U;
        if (elapsed_ms >= timeout_ms) {
            return ESP_VISION_LIBS_BUSY;
        }
        uint64_t remaining = timeout_ms - elapsed_ms;
        if (remaining > DISPLAY_MEDIA_WAIT_SLICE_MS) {
            remaining = DISPLAY_MEDIA_WAIT_SLICE_MS;
        }
        wait_ticks = pdMS_TO_TICKS((uint32_t)remaining);
        if (!wait_ticks) {
            wait_ticks = 1;
        }
    }
    xSemaphoreTake(executor->state_changed, wait_ticks);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_display_media_executor_wait(
    esp_vision_display_media_executor_t executor,
    esp_vision_display_media_ticket_t ticket,
    uint32_t timeout_ms,
    esp_vision_libs_status_t *result_status,
    bool *quiescent)
{
    if (!executor || !ticket || !result_status || !quiescent) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *result_status = ESP_VISION_LIBS_NOT_INITIALIZED;
    *quiescent = false;
    if (xTaskGetCurrentTaskHandle() == executor->worker) {
        return ESP_VISION_LIBS_BUSY;
    }
    const int64_t start_us = esp_timer_get_time();
    for (;;) {
        if (!media_executor_lock(executor)) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        if (executor->ticket != ticket || executor->job_state == DISPLAY_MEDIA_JOB_IDLE) {
            media_executor_unlock(executor);
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        if (executor->present_done) {
            *result_status = executor->present_status;
            *quiescent = executor->present_quiescent;
            media_executor_unlock(executor);
            return ESP_VISION_LIBS_OK;
        }
        media_executor_unlock(executor);
        esp_vision_libs_status_t wait_status = wait_for_state_change(executor, start_us, timeout_ms);
        if (wait_status != ESP_VISION_LIBS_OK) {
            return wait_status;
        }
    }
}

esp_vision_libs_status_t esp_vision_display_media_executor_get_view(
    esp_vision_display_media_executor_t executor,
    esp_vision_display_media_ticket_t ticket,
    esp_vision_libs_image_view_t *out)
{
    if (!executor || !ticket || !out) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!media_executor_lock(executor)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    esp_vision_libs_status_t status = ESP_VISION_LIBS_INVALID_ARGUMENT;
    if (executor->ticket == ticket && executor->job_state == DISPLAY_MEDIA_JOB_COMPLETE &&
            executor->present_status == ESP_VISION_LIBS_OK && executor->present_quiescent) {
        status = esp_vision_display_media_frame_lease_get_view(&executor->lease, out);
    }
    media_executor_unlock(executor);
    return status;
}

esp_vision_libs_status_t esp_vision_display_media_executor_recover(
    esp_vision_display_media_executor_t executor,
    esp_vision_display_media_ticket_t ticket,
    esp_vision_display_media_recovery_id_t *out_recovery_id)
{
    if (!executor || !ticket || !out_recovery_id) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out_recovery_id = 0;
    if (!media_executor_lock(executor)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (executor->ticket != ticket || executor->job_state == DISPLAY_MEDIA_JOB_IDLE) {
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (executor->job_state != DISPLAY_MEDIA_JOB_QUARANTINED || !executor->present_done || executor->currently_quiescent) {
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_BUSY;
    }
    if (!executor->config.recover) {
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (executor->last_recovery_id == UINT64_MAX) {
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_BUSY;
    }
    executor->recovery_id = ++executor->last_recovery_id;
    executor->recovery_done = false;
    executor->recovery_quiescent = false;
    executor->recovery_status = ESP_VISION_LIBS_NOT_INITIALIZED;
    executor->job_state = DISPLAY_MEDIA_JOB_RECOVERY_QUEUED;
    *out_recovery_id = executor->recovery_id;
    media_executor_unlock(executor);
    xSemaphoreGive(executor->wake);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_display_media_executor_wait_recovery(
    esp_vision_display_media_executor_t executor,
    esp_vision_display_media_ticket_t ticket,
    esp_vision_display_media_recovery_id_t recovery_id,
    uint32_t timeout_ms,
    esp_vision_libs_status_t *result_status,
    bool *quiescent)
{
    if (!executor || !ticket || !recovery_id || !result_status || !quiescent) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *result_status = ESP_VISION_LIBS_NOT_INITIALIZED;
    *quiescent = false;
    if (xTaskGetCurrentTaskHandle() == executor->worker) {
        return ESP_VISION_LIBS_BUSY;
    }
    const int64_t start_us = esp_timer_get_time();
    for (;;) {
        if (!media_executor_lock(executor)) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        if (executor->ticket != ticket || executor->recovery_id != recovery_id ||
                executor->job_state == DISPLAY_MEDIA_JOB_IDLE) {
            media_executor_unlock(executor);
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        if (executor->recovery_done) {
            *result_status = executor->recovery_status;
            *quiescent = executor->recovery_quiescent;
            media_executor_unlock(executor);
            return ESP_VISION_LIBS_OK;
        }
        media_executor_unlock(executor);
        esp_vision_libs_status_t wait_status = wait_for_state_change(executor, start_us, timeout_ms);
        if (wait_status != ESP_VISION_LIBS_OK) {
            return wait_status;
        }
    }
}

esp_vision_libs_status_t esp_vision_display_media_executor_ack(
    esp_vision_display_media_executor_t executor,
    esp_vision_display_media_ticket_t ticket,
    esp_vision_display_media_frame_lease_t *out_lease)
{
    if (!executor || !ticket || (out_lease && !frame_lease_is_empty(out_lease))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!media_executor_lock(executor)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (executor->ticket != ticket || executor->job_state == DISPLAY_MEDIA_JOB_IDLE) {
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!executor->present_done || !executor->currently_quiescent ||
            (executor->job_state != DISPLAY_MEDIA_JOB_COMPLETE && executor->job_state != DISPLAY_MEDIA_JOB_RECOVERED)) {
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_BUSY;
    }
    if (out_lease) {
        *out_lease = executor->lease;
        frame_lease_clear(&executor->lease);
    } else {
        esp_vision_display_media_frame_pool_t pool = executor->lease.pool;
        if (!pool || !media_pool_lock(pool)) {
            media_executor_unlock(executor);
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        display_media_media_slot_t *slot = NULL;
        display_media_media_lease_record_t *record = NULL;
        if (!validate_lease_locked(&executor->lease, &slot, &record)) {
            media_pool_unlock(pool);
            media_executor_unlock(executor);
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        release_lease_locked(pool, &executor->lease, slot, record);
        media_pool_unlock(pool);
    }
    executor->job_state = DISPLAY_MEDIA_JOB_IDLE;
    executor->ticket = 0;
    executor->recovery_id = 0;
    executor->present_done = false;
    executor->present_quiescent = false;
    executor->currently_quiescent = false;
    executor->recovery_done = false;
    media_executor_unlock(executor);
    signal_state_changed(executor);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_display_media_executor_get_core(
    esp_vision_display_media_executor_t executor,
    int32_t *configured_core,
    int32_t *worker_core)
{
    if (!executor || !configured_core || !worker_core) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *configured_core = -1;
    *worker_core = -1;
    if (!media_executor_lock(executor)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    *configured_core = executor->configured_core;
    *worker_core = executor->observed_core;
    media_executor_unlock(executor);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_display_media_executor_get_info(
    esp_vision_display_media_executor_t executor,
    esp_vision_display_media_executor_info_t *out)
{
    if (!executor || !out) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = (esp_vision_display_media_executor_info_t) {
        0
    };
    if (!media_executor_lock(executor)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    uint32_t high_water_bytes = 0;
    if (executor->worker && !executor->stopped) {
        high_water_bytes = (uint32_t)uxTaskGetStackHighWaterMark2(executor->worker) * sizeof(StackType_t);
    }
    *out = (esp_vision_display_media_executor_info_t) {
        .configured_core = executor->configured_core,
        .worker_core = executor->observed_core,
        .task_stack_bytes = executor->stack_bytes,
        .stack_high_water_bytes = high_water_bytes,
        .task_priority = executor->priority,
        .job_active = executor->job_state != DISPLAY_MEDIA_JOB_IDLE,
        .job_quarantined = executor->present_done && !executor->currently_quiescent,
    };
    media_executor_unlock(executor);
    return ESP_VISION_LIBS_OK;
}

static void media_executor_request_stop(esp_vision_display_media_executor_t executor)
{
    if (!executor->stopping) {
        executor->stopping = true;
        xSemaphoreGive(executor->wake);
    }
}

static bool media_executor_delete_stopped(esp_vision_display_media_executor_t executor)
{
    if (executor->worker) {
        if (eTaskGetState(executor->worker) != eSuspended) {
            return false;
        }
        /* The worker suspended itself after signaling exit. Its stack/TCB are
         * application-owned static buffers, so deletion needs no helper task. */
        vTaskDelete(executor->worker);
        executor->worker = NULL;
    }
    media_executor_free_sync(executor);
    return true;
}

static void media_executor_stop_and_join(esp_vision_display_media_executor_t executor)
{
    if (!media_executor_lock(executor)) {
        return;
    }
    if (executor->job_state != DISPLAY_MEDIA_JOB_IDLE) {
        media_executor_unlock(executor);
        return;
    }
    media_executor_request_stop(executor);
    media_executor_unlock(executor);
    xSemaphoreTake(executor->exited, portMAX_DELAY);
    while (eTaskGetState(executor->worker) != eSuspended) {
        vTaskDelay(1);
    }
    (void)media_executor_delete_stopped(executor);
}

esp_vision_libs_status_t esp_vision_display_media_executor_rebind_core(
    esp_vision_display_media_executor_t *executor_ptr,
    int32_t core_id)
{
    if (!executor_ptr || !*executor_ptr || !media_core_is_valid(core_id)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_display_media_executor_t old = *executor_ptr;
    if (!media_executor_lock(old)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (old->stopping || old->stopped || old->job_state != DISPLAY_MEDIA_JOB_IDLE) {
        media_executor_unlock(old);
        return ESP_VISION_LIBS_BUSY;
    }
    esp_vision_display_media_executor_config_t config = old->config;
    media_executor_unlock(old);
    config.core_id = core_id;

    esp_vision_libs_status_t status;
    esp_vision_display_media_executor_t replacement = media_executor_create_internal(&config, &status);
    if (!replacement) {
        return status;
    }
    if (!media_executor_lock(old)) {
        media_executor_stop_and_join(replacement);
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (old->stopping || old->stopped || old->job_state != DISPLAY_MEDIA_JOB_IDLE) {
        media_executor_unlock(old);
        media_executor_stop_and_join(replacement);
        return ESP_VISION_LIBS_BUSY;
    }
    media_executor_request_stop(old);
    media_executor_unlock(old);
    xSemaphoreTake(old->exited, portMAX_DELAY);
    while (eTaskGetState(old->worker) != eSuspended) {
        vTaskDelay(1);
    }
    if (!media_executor_delete_stopped(old)) {
        media_executor_stop_and_join(replacement);
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    *executor_ptr = replacement;
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_display_media_executor_destroy(
    esp_vision_display_media_executor_t executor)
{
    if (!executor) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!media_executor_lock(executor)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (executor->job_state != DISPLAY_MEDIA_JOB_IDLE) {
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_BUSY;
    }
    if (!executor->stopping) {
        media_executor_request_stop(executor);
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_BUSY;
    }
    if (!executor->stopped && xSemaphoreTake(executor->exited, 0) != pdTRUE) {
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_BUSY;
    }
    executor->stopped = true;
    if (executor->worker && eTaskGetState(executor->worker) != eSuspended) {
        media_executor_unlock(executor);
        return ESP_VISION_LIBS_BUSY;
    }
    media_executor_unlock(executor);
    if (!media_executor_delete_stopped(executor)) {
        return ESP_VISION_LIBS_BUSY;
    }
    return ESP_VISION_LIBS_OK;
}
