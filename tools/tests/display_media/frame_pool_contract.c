/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#define _POSIX_C_SOURCE 200809L
#include "display_media.h"
#include "esp_vision_libs/image/transform.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "host_runtime.h"

#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define REQUIRE(expression) do { \
    if (!(expression)) { \
        fprintf(stderr, "MEDIA_POOL_CONTRACT_FAIL %s:%d: %s\n", __FILE__, __LINE__, #expression); \
        return 1; \
    } \
} while (0)

static esp_vision_display_media_frame_pool_config_t pool_config(uint32_t frames,
                                                                uint32_t leases,
                                                                uint32_t width,
                                                                uint32_t height,
                                                                esp_vision_libs_pixel_format_t format)
{
    esp_vision_display_media_frame_pool_config_t config = ESP_VISION_DISPLAY_MEDIA_FRAME_POOL_CONFIG_INIT;
    config.frame_count = frames;
    config.max_leases = leases;
    config.width = width;
    config.height = height;
    config.format = format;
    config.memory = ESP_VISION_DISPLAY_MEDIA_MEMORY_PSRAM;
    config.row_alignment = 1;
    config.buffer_alignment = 16;
    return config;
}

static int test_row_layout(uint32_t width, size_t expected_row_bytes, int32_t test_x)
{
    esp_vision_display_media_frame_pool_config_t config =
        pool_config(1, 2, width, 2, ESP_VISION_LIBS_GRAY1);
    esp_vision_display_media_frame_pool_t pool = NULL;
    REQUIRE(esp_vision_display_media_frame_pool_create(&config, &pool) == ESP_VISION_LIBS_OK);
    esp_vision_display_media_frame_pool_info_t info = {0};
    REQUIRE(esp_vision_display_media_frame_pool_get_info(pool, &info) == ESP_VISION_LIBS_OK);
    REQUIRE(info.stride_bytes == expected_row_bytes);
    REQUIRE(info.frame_storage_bytes == 16);

    esp_vision_display_media_frame_lease_t lease = {0};
    REQUIRE(esp_vision_display_media_frame_pool_acquire(pool, 0, &lease) == ESP_VISION_LIBS_OK);
    esp_vision_libs_image_buffer_t buffer = {0};
    REQUIRE(esp_vision_display_media_frame_lease_get_buffer(&lease, &buffer) == ESP_VISION_LIBS_OK);
    REQUIRE(buffer.width == width && buffer.height == 2 && buffer.stride_bytes == expected_row_bytes);
    REQUIRE(((uintptr_t)buffer.data & 15U) == 0);
    memset(buffer.data, 0, buffer.capacity_bytes);
    REQUIRE(esp_vision_libs_image_set_pixel(&buffer, test_x, 1, 1) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_lease_seal(&lease) == ESP_VISION_LIBS_OK);

    esp_vision_libs_image_view_t view = {0};
    REQUIRE(esp_vision_display_media_frame_lease_get_view(&lease, &view) == ESP_VISION_LIBS_OK);
    REQUIRE(view.size_bytes == expected_row_bytes * 2);
    esp_vision_libs_pixel_t pixel = {0};
    REQUIRE(esp_vision_libs_image_get_pixel(&view, test_x, 1, &pixel) == ESP_VISION_LIBS_OK);
    REQUIRE(pixel.native_value == 1);
    REQUIRE(esp_vision_libs_image_get_pixel(&view, test_x ? test_x - 1 : 0,
                                            test_x ? 1 : 0, &pixel) == ESP_VISION_LIBS_OK);
    REQUIRE(pixel.native_value == 0);
    REQUIRE(esp_vision_display_media_frame_lease_release(&lease) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_pool_destroy(pool) == ESP_VISION_LIBS_OK);
    return 0;
}

typedef struct {
    esp_vision_display_media_frame_pool_t pool;
    esp_vision_libs_status_t status;
    esp_vision_display_media_frame_lease_t lease;
} acquire_thread_context_t;

static void *acquire_thread(void *argument)
{
    acquire_thread_context_t *context = argument;
    context->status = esp_vision_display_media_frame_pool_acquire(context->pool, 1000, &context->lease);
    return NULL;
}

static void short_sleep(void)
{
    const struct timespec duration = {.tv_sec = 0, .tv_nsec = 15000000L};
    nanosleep(&duration, NULL);
}

static int test_lease_ownership_and_capacity(void)
{
    esp_vision_display_media_frame_pool_config_t config =
        pool_config(2, 4, 8, 4, ESP_VISION_LIBS_RGB565_LE);
    esp_vision_display_media_frame_pool_t pool = NULL;
    REQUIRE(esp_vision_display_media_frame_pool_create(&config, &pool) == ESP_VISION_LIBS_OK);
    REQUIRE((media_test_last_heap_capabilities() & (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) ==
            (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    REQUIRE((media_test_last_heap_capabilities() & MALLOC_CAP_INTERNAL) == 0);
    REQUIRE(media_test_last_heap_alignment() == 16);

    esp_vision_display_media_frame_lease_t first = {0}, second = {0}, overflow = {0};
    REQUIRE(esp_vision_display_media_frame_pool_acquire(pool, 0, &first) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_pool_acquire(pool, 0, &second) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_pool_acquire(pool, 0, &overflow) == ESP_VISION_LIBS_BUSY);
    REQUIRE(overflow.pool == NULL);

    esp_vision_libs_image_buffer_t buffer = {0};
    REQUIRE(esp_vision_display_media_frame_lease_get_buffer(&first, &buffer) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_lease_seal(&first) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_lease_get_buffer(&first, &buffer) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    REQUIRE(esp_vision_display_media_frame_lease_retain(&first, &overflow) == ESP_VISION_LIBS_OK);
    REQUIRE(overflow.lease_index != first.lease_index || overflow.lease_generation != first.lease_generation);

    esp_vision_display_media_frame_pool_info_t info = {0};
    REQUIRE(esp_vision_display_media_frame_pool_get_info(pool, &info) == ESP_VISION_LIBS_OK);
    REQUIRE(info.active_leases == 3);
    REQUIRE(esp_vision_display_media_frame_pool_destroy(pool) == ESP_VISION_LIBS_BUSY);

    esp_vision_display_media_frame_pool_t other_pool = NULL;
    REQUIRE(esp_vision_display_media_frame_pool_create(&config, &other_pool) == ESP_VISION_LIBS_OK);
    esp_vision_display_media_frame_lease_t retained = overflow;
    retained.pool = other_pool;
    esp_vision_libs_image_view_t view = {0};
    REQUIRE(esp_vision_display_media_frame_lease_get_view(&retained, &view) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    retained = overflow;
    REQUIRE(esp_vision_display_media_frame_lease_get_view(&retained, &view) == ESP_VISION_LIBS_OK);
    REQUIRE(view.width == 8 && view.height == 4 && view.format == ESP_VISION_LIBS_RGB565_LE);

    REQUIRE(esp_vision_display_media_frame_lease_release(&first) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_lease_get_view(&first, &view) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    REQUIRE(esp_vision_display_media_frame_lease_release(&first) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    REQUIRE(esp_vision_display_media_frame_lease_retain(&retained, &overflow) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    REQUIRE(esp_vision_display_media_frame_lease_release(&overflow) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_lease_release(&second) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_pool_get_info(pool, &info) == ESP_VISION_LIBS_OK);
    REQUIRE(info.active_leases == 0);
    REQUIRE(esp_vision_display_media_frame_pool_destroy(pool) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_pool_destroy(other_pool) == ESP_VISION_LIBS_OK);

    config = pool_config(1, 2, 8, 4, ESP_VISION_LIBS_RGB565_LE);
    pool = NULL;
    REQUIRE(esp_vision_display_media_frame_pool_create(&config, &pool) == ESP_VISION_LIBS_OK);
    esp_vision_display_media_frame_lease_t limited = {0}, retained_once = {0}, no_capacity = {0};
    REQUIRE(esp_vision_display_media_frame_pool_acquire(pool, 0, &limited) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_lease_seal(&limited) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_lease_retain(&limited, &retained_once) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_lease_retain(&limited, &no_capacity) != ESP_VISION_LIBS_OK);
    REQUIRE(no_capacity.pool == NULL);
    REQUIRE(esp_vision_display_media_frame_lease_release(&limited) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_lease_release(&retained_once) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_pool_destroy(pool) == ESP_VISION_LIBS_OK);
    return 0;
}

static int test_pool_creation_failures(void)
{
    for (size_t failure = 1; failure <= 3; ++failure) {
        media_test_runtime_reset();
        media_test_fail_calloc_at(failure);
        esp_vision_display_media_frame_pool_config_t config =
            pool_config(2, 4, 12, 8, ESP_VISION_LIBS_RGB565_LE);
        esp_vision_display_media_frame_pool_t pool = (esp_vision_display_media_frame_pool_t)(uintptr_t)1;
        REQUIRE(esp_vision_display_media_frame_pool_create(&config, &pool) == ESP_VISION_LIBS_NO_MEMORY);
        REQUIRE(pool == NULL);
        REQUIRE(media_test_heap_live_blocks() == 0);
        REQUIRE(media_test_semaphore_live_count() == 0);
    }

    for (size_t failure = 1; failure <= 2; ++failure) {
        media_test_runtime_reset();
        media_test_fail_semaphore_at(failure);
        esp_vision_display_media_frame_pool_config_t config =
            pool_config(2, 4, 12, 8, ESP_VISION_LIBS_RGB565_LE);
        esp_vision_display_media_frame_pool_t pool = NULL;
        REQUIRE(esp_vision_display_media_frame_pool_create(&config, &pool) == ESP_VISION_LIBS_NO_MEMORY);
        REQUIRE(pool == NULL);
        REQUIRE(media_test_heap_live_blocks() == 0);
        REQUIRE(media_test_semaphore_live_count() == 0);
    }

    media_test_runtime_reset();
    media_test_fail_heap_at(1);
    esp_vision_display_media_frame_pool_config_t config =
        pool_config(2, 4, 12, 8, ESP_VISION_LIBS_RGB565_LE);
    esp_vision_display_media_frame_pool_t pool = NULL;
    REQUIRE(esp_vision_display_media_frame_pool_create(&config, &pool) == ESP_VISION_LIBS_NO_MEMORY);
    REQUIRE(pool == NULL);
    REQUIRE(media_test_heap_live_blocks() == 0);
    REQUIRE(media_test_semaphore_live_count() == 0);
    return 0;
}

static int test_config_validation_and_dma_flags(void)
{
    esp_vision_display_media_frame_pool_config_t config =
        pool_config(2, 4, 8, 4, ESP_VISION_LIBS_RGB565_LE);
    esp_vision_display_media_frame_pool_t pool = NULL;
    config.row_alignment = 3;
    REQUIRE(esp_vision_display_media_frame_pool_create(&config, &pool) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    config = pool_config(2, 4, 8, 4, ESP_VISION_LIBS_RGB565_LE);
    config.stride_bytes = 15;
    REQUIRE(esp_vision_display_media_frame_pool_create(&config, &pool) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    config = pool_config(2, 4, 8, 4, ESP_VISION_LIBS_RGB565_LE);
    config.format = (esp_vision_libs_pixel_format_t)999;
    REQUIRE(esp_vision_display_media_frame_pool_create(&config, &pool) == ESP_VISION_LIBS_UNSUPPORTED);
    config = pool_config(2, 4, 8, 4, ESP_VISION_LIBS_RGB565_LE);
    config.dma_capable = true;
    REQUIRE(esp_vision_display_media_frame_pool_create(&config, &pool) == ESP_VISION_LIBS_OK);
    REQUIRE(media_test_last_heap_capabilities() & MALLOC_CAP_DMA);
    REQUIRE(esp_vision_display_media_frame_pool_destroy(pool) == ESP_VISION_LIBS_OK);
    return 0;
}

static int test_waiting_acquire_and_no_per_frame_allocation(void)
{
    esp_vision_display_media_frame_pool_config_t config =
        pool_config(1, 2, 8, 4, ESP_VISION_LIBS_RGB565_LE);
    esp_vision_display_media_frame_pool_t pool = NULL;
    REQUIRE(esp_vision_display_media_frame_pool_create(&config, &pool) == ESP_VISION_LIBS_OK);
    esp_vision_display_media_frame_lease_t held = {0};
    REQUIRE(esp_vision_display_media_frame_pool_acquire(pool, 0, &held) == ESP_VISION_LIBS_OK);
    size_t heap_calls = media_test_heap_calls();
    const int64_t start = esp_timer_get_time();
    esp_vision_display_media_frame_lease_t timeout = {0};
    REQUIRE(esp_vision_display_media_frame_pool_acquire(pool, 15, &timeout) == ESP_VISION_LIBS_BUSY);
    const int64_t elapsed = esp_timer_get_time() - start;
    REQUIRE(elapsed >= 8000 && elapsed < 300000);
    REQUIRE(media_test_heap_calls() == heap_calls);

    acquire_thread_context_t context = {.pool = pool, .status = ESP_VISION_LIBS_BACKEND_ERROR};
    pthread_t thread;
    REQUIRE(pthread_create(&thread, NULL, acquire_thread, &context) == 0);
    short_sleep();
    REQUIRE(esp_vision_display_media_frame_lease_release(&held) == ESP_VISION_LIBS_OK);
    REQUIRE(pthread_join(thread, NULL) == 0);
    REQUIRE(context.status == ESP_VISION_LIBS_OK);
    REQUIRE(context.lease.pool == pool);
    REQUIRE(esp_vision_display_media_frame_lease_release(&context.lease) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_pool_destroy(pool) == ESP_VISION_LIBS_OK);
    return 0;
}

int main(void)
{
    media_test_runtime_reset();
    if (test_row_layout(1, 4, 0) || test_row_layout(17, 4, 16) || test_row_layout(33, 8, 32) ||
            test_lease_ownership_and_capacity() || test_pool_creation_failures() ||
            test_config_validation_and_dma_flags() || test_waiting_acquire_and_no_per_frame_allocation()) {
        return 1;
    }
    REQUIRE(media_test_heap_live_blocks() == 0);
    REQUIRE(media_test_semaphore_live_count() == 0);
    REQUIRE(media_test_task_live_count() == 0);
    puts("ESP_VISION_DISPLAY_MEDIA_FRAME_POOL_PASS");
    return 0;
}

// Only native pixel layout is under test. Supply the GRAY1 color conversion independently.
void evl_image_backend_read_rgb(const esp_vision_libs_image_view_t *image, uint32_t x, uint32_t y, float rgb[3])
{
    assert(image->format == ESP_VISION_LIBS_GRAY1);
    const uint8_t *row = (const uint8_t *)image->data + y * image->stride_bytes;
    rgb[0] = rgb[1] = rgb[2] = (row[x / 8] & (1U << (x % 8))) ? 255 : 0;
}
