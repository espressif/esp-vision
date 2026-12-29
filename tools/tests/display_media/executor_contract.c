/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#define _POSIX_C_SOURCE 200809L
#include "display_media.h"
#include "esp_timer.h"
#include "host_runtime.h"
#include "freertos/task.h"

/* Include the production translation unit here only so this fault-injection
 * harness can corrupt the executor's private copied lease for one call. */
#include "display_media.c"

#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define REQUIRE(expression) do { \
    if (!(expression)) { \
        fprintf(stderr, "MEDIA_EXECUTOR_CONTRACT_FAIL %s:%d: %s\n", __FILE__, __LINE__, #expression); \
        return 1; \
    } \
} while (0)

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    esp_vision_libs_status_t present_status;
    esp_vision_libs_status_t recover_status;
    bool present_quiescent;
    bool recover_quiescent;
    bool hold_present;
    bool present_entered;
    bool release_present;
    bool hold_recover;
    bool recover_entered;
    bool release_recover;
    bool mutate_temporarily;
    size_t present_calls;
    size_t recover_calls;
    size_t callbacks_active;
    size_t max_callbacks_active;
    int32_t observed_core;
    uint8_t *last_data;
    size_t last_capacity;
    esp_vision_display_media_executor_t executor;
    bool check_callback_self_wait;
    esp_vision_libs_status_t callback_self_wait_status;
    int64_t callback_self_wait_us;
} fake_driver_t;

static uint64_t data_hash(const uint8_t *data, size_t size)
{
    uint64_t value = 1469598103934665603ULL;
    for (size_t index = 0; index < size; ++index) {
        value = (value ^ data[index]) * 1099511628211ULL;
    }
    return value;
}

static void driver_init(fake_driver_t *driver)
{
    memset(driver, 0, sizeof(*driver));
    assert(pthread_mutex_init(&driver->lock, NULL) == 0);
    assert(pthread_cond_init(&driver->changed, NULL) == 0);
    driver->present_status = ESP_VISION_LIBS_OK;
    driver->recover_status = ESP_VISION_LIBS_OK;
    driver->present_quiescent = true;
    driver->recover_quiescent = true;
    driver->observed_core = -1;
}

static void driver_deinit(fake_driver_t *driver)
{
    pthread_cond_destroy(&driver->changed);
    pthread_mutex_destroy(&driver->lock);
}

static esp_vision_libs_status_t fake_present(void *context,
                                             esp_vision_libs_image_buffer_t *frame,
                                             bool *quiescent)
{
    fake_driver_t *driver = context;
    pthread_mutex_lock(&driver->lock);
    ++driver->callbacks_active;
    if (driver->callbacks_active > driver->max_callbacks_active) {
        driver->max_callbacks_active = driver->callbacks_active;
    }
    ++driver->present_calls;
    driver->observed_core = xPortGetCoreID();
    driver->last_data = frame->data;
    driver->last_capacity = frame->capacity_bytes;
    const uint8_t before = ((uint8_t *)frame->data)[0];
    if (driver->mutate_temporarily) {
        ((uint8_t *)frame->data)[0] ^= 0xffU;
        ((uint8_t *)frame->data)[0] = before;
    }
    if (driver->check_callback_self_wait) {
        driver->check_callback_self_wait = false;
        esp_vision_display_media_executor_t executor = driver->executor;
        pthread_mutex_unlock(&driver->lock);
        int64_t start = esp_timer_get_time();
        esp_vision_libs_status_t result_status = ESP_VISION_LIBS_OK;
        bool result_quiescent = true;
        esp_vision_libs_status_t wait_status = esp_vision_display_media_executor_wait(
                                                   executor, 1, 100, &result_status, &result_quiescent);
        driver->callback_self_wait_us = esp_timer_get_time() - start;
        driver->callback_self_wait_status = wait_status;
        pthread_mutex_lock(&driver->lock);
    }
    driver->present_entered = true;
    pthread_cond_broadcast(&driver->changed);
    while (driver->hold_present && !driver->release_present) {
        pthread_cond_wait(&driver->changed, &driver->lock);
    }
    *quiescent = driver->present_quiescent;
    const esp_vision_libs_status_t result = driver->present_status;
    --driver->callbacks_active;
    pthread_cond_broadcast(&driver->changed);
    pthread_mutex_unlock(&driver->lock);
    return result;
}

static esp_vision_libs_status_t fake_recover(void *context,
                                             esp_vision_libs_image_buffer_t *frame,
                                             bool *quiescent)
{
    fake_driver_t *driver = context;
    pthread_mutex_lock(&driver->lock);
    ++driver->callbacks_active;
    if (driver->callbacks_active > driver->max_callbacks_active) {
        driver->max_callbacks_active = driver->callbacks_active;
    }
    ++driver->recover_calls;
    driver->observed_core = xPortGetCoreID();
    assert(frame->data == driver->last_data);
    driver->recover_entered = true;
    pthread_cond_broadcast(&driver->changed);
    while (driver->hold_recover && !driver->release_recover) {
        pthread_cond_wait(&driver->changed, &driver->lock);
    }
    *quiescent = driver->recover_quiescent;
    const esp_vision_libs_status_t result = driver->recover_status;
    --driver->callbacks_active;
    pthread_cond_broadcast(&driver->changed);
    pthread_mutex_unlock(&driver->lock);
    return result;
}

static bool wait_flag(fake_driver_t *driver, bool *flag, uint32_t timeout_ms)
{
    struct timespec deadline;
    assert(clock_gettime(CLOCK_REALTIME, &deadline) == 0);
    uint64_t ns = (uint64_t)deadline.tv_nsec + (uint64_t)timeout_ms * 1000000ULL;
    deadline.tv_sec += (time_t)(ns / 1000000000ULL);
    deadline.tv_nsec = (long)(ns % 1000000000ULL);
    pthread_mutex_lock(&driver->lock);
    while (!*flag) {
        int status = pthread_cond_timedwait(&driver->changed, &driver->lock, &deadline);
        if (status != 0) {
            pthread_mutex_unlock(&driver->lock);
            return false;
        }
    }
    pthread_mutex_unlock(&driver->lock);
    return true;
}

static void release_present(fake_driver_t *driver)
{
    pthread_mutex_lock(&driver->lock);
    driver->release_present = true;
    driver->hold_present = false;
    pthread_cond_broadcast(&driver->changed);
    pthread_mutex_unlock(&driver->lock);
}

static void release_recover(fake_driver_t *driver)
{
    pthread_mutex_lock(&driver->lock);
    driver->release_recover = true;
    driver->hold_recover = false;
    pthread_cond_broadcast(&driver->changed);
    pthread_mutex_unlock(&driver->lock);
}

static esp_vision_display_media_frame_pool_config_t make_pool_config(void)
{
    esp_vision_display_media_frame_pool_config_t config = ESP_VISION_DISPLAY_MEDIA_FRAME_POOL_CONFIG_INIT;
    config.frame_count = 2;
    config.max_leases = 6;
    config.width = 8;
    config.height = 4;
    config.format = ESP_VISION_LIBS_GRAY8;
    config.memory = ESP_VISION_DISPLAY_MEDIA_MEMORY_INTERNAL;
    return config;
}

static esp_vision_display_media_frame_lease_t make_frame(esp_vision_display_media_frame_pool_t pool,
                                                         uint8_t base,
                                                         uint64_t *hash_out)
{
    esp_vision_display_media_frame_lease_t lease = {0};
    assert(esp_vision_display_media_frame_pool_acquire(pool, 0, &lease) == ESP_VISION_LIBS_OK);
    esp_vision_libs_image_buffer_t buffer = {0};
    assert(esp_vision_display_media_frame_lease_get_buffer(&lease, &buffer) == ESP_VISION_LIBS_OK);
    for (size_t index = 0; index < buffer.capacity_bytes; ++index) {
        ((uint8_t *)buffer.data)[index] = (uint8_t)(base + index);
    }
    *hash_out = data_hash(buffer.data, buffer.capacity_bytes);
    assert(esp_vision_display_media_frame_lease_seal(&lease) == ESP_VISION_LIBS_OK);
    return lease;
}

static esp_vision_display_media_executor_config_t make_executor_config(fake_driver_t *driver, int32_t core)
{
    esp_vision_display_media_executor_config_t config = ESP_VISION_DISPLAY_MEDIA_EXECUTOR_CONFIG_INIT;
    config.core_id = core;
    config.task_stack_bytes = 8192;
    config.present = fake_present;
    config.recover = fake_recover;
    config.context = driver;
    return config;
}

static int test_executor_creation_failures(void)
{
    media_test_runtime_reset();
    fake_driver_t driver;
    driver_init(&driver);
    esp_vision_display_media_executor_config_t config = make_executor_config(&driver, 0);
    esp_vision_display_media_executor_t executor = NULL;

    for (size_t failure = 1; failure <= 4; ++failure) {
        media_test_fail_semaphore_at(failure);
        REQUIRE(esp_vision_display_media_executor_create(&config, &executor) == ESP_VISION_LIBS_NO_MEMORY);
        REQUIRE(executor == NULL);
        REQUIRE(media_test_semaphore_live_count() == 0);
        REQUIRE(media_test_heap_live_blocks() == 0);
    }
    media_test_fail_semaphore_at(0);

    media_test_fail_calloc_at(1);
    REQUIRE(esp_vision_display_media_executor_create(&config, &executor) == ESP_VISION_LIBS_NO_MEMORY);
    REQUIRE(executor == NULL && media_test_heap_live_blocks() == 0);
    media_test_fail_calloc_at(0);

    for (size_t failure = 1; failure <= 2; ++failure) {
        media_test_fail_heap_at(failure);
        REQUIRE(esp_vision_display_media_executor_create(&config, &executor) == ESP_VISION_LIBS_NO_MEMORY);
        REQUIRE(executor == NULL);
        REQUIRE(media_test_heap_live_blocks() == 0);
        REQUIRE(media_test_semaphore_live_count() == 0);
    }
    media_test_fail_heap_at(0);

    media_test_fail_task_at(1);
    REQUIRE(esp_vision_display_media_executor_create(&config, &executor) == ESP_VISION_LIBS_NO_MEMORY);
    REQUIRE(executor == NULL);
    REQUIRE(media_test_heap_live_blocks() == 0);
    REQUIRE(media_test_semaphore_live_count() == 0);
    REQUIRE(media_test_task_live_count() == 0);
    media_test_fail_task_at(0);

    config.core_id = 2;
    REQUIRE(esp_vision_display_media_executor_create(&config, &executor) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    REQUIRE(executor == NULL);
    driver_deinit(&driver);
    REQUIRE(media_test_heap_live_blocks() == 0);
    REQUIRE(media_test_semaphore_live_count() == 0);
    return 0;
}

typedef struct {
    const uint8_t *data;
    size_t size;
    uint64_t hash;
} dma_read_context_t;

static void *dma_read_after_present(void *argument)
{
    dma_read_context_t *context = argument;
    context->hash = data_hash(context->data, context->size);
    return NULL;
}

static int test_submit_wait_ack_and_core(void)
{
    fake_driver_t driver;
    driver_init(&driver);
    esp_vision_display_media_frame_pool_config_t pool_config = make_pool_config();
    esp_vision_display_media_frame_pool_t pool = NULL;
    REQUIRE(esp_vision_display_media_frame_pool_create(&pool_config, &pool) == ESP_VISION_LIBS_OK);
    esp_vision_display_media_frame_pool_info_t pool_info = {0};

    esp_vision_display_media_executor_config_t executor_config = make_executor_config(&driver, 1);
    esp_vision_display_media_executor_t executor = NULL;
    REQUIRE(esp_vision_display_media_executor_create(&executor_config, &executor) == ESP_VISION_LIBS_OK);
    driver.executor = executor;
    esp_vision_display_media_executor_info_t info = {0};
    REQUIRE(esp_vision_display_media_executor_get_info(executor, &info) == ESP_VISION_LIBS_OK);
    REQUIRE(info.worker_core == 1 && info.configured_core == 1);
    REQUIRE(info.task_stack_bytes == 8192 && info.stack_high_water_bytes <= info.task_stack_bytes);
    REQUIRE(info.stack_high_water_bytes >= 1024 && info.task_priority == 1);

    pthread_mutex_lock(&driver.lock);
    driver.hold_present = true;
    driver.mutate_temporarily = true;
    driver.check_callback_self_wait = true;
    pthread_mutex_unlock(&driver.lock);

    uint64_t expected_hash = 0;
    esp_vision_display_media_frame_lease_t lease = make_frame(pool, 0x20, &expected_hash);
    esp_vision_display_media_frame_lease_t retained = {0};
    REQUIRE(esp_vision_display_media_frame_lease_retain(&lease, &retained) == ESP_VISION_LIBS_OK);
    esp_vision_display_media_ticket_t ticket = 0;
    REQUIRE(esp_vision_display_media_executor_submit(executor, &lease, &ticket) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    REQUIRE(lease.pool == pool && ticket == 0);
    REQUIRE(esp_vision_display_media_frame_lease_release(&retained) == ESP_VISION_LIBS_OK);

    REQUIRE(esp_vision_display_media_executor_submit(executor, &lease, &ticket) == ESP_VISION_LIBS_OK);
    REQUIRE(lease.pool == NULL && ticket != 0);
    REQUIRE(wait_flag(&driver, &driver.present_entered, 1000));

    uint64_t second_hash = 0;
    esp_vision_display_media_frame_lease_t second = make_frame(pool, 0x80, &second_hash);
    esp_vision_display_media_ticket_t second_ticket = 0;
    REQUIRE(esp_vision_display_media_executor_submit(executor, &second, &second_ticket) == ESP_VISION_LIBS_BUSY);
    REQUIRE(second.pool == pool && second_ticket == 0);
    int32_t before_core = -1, actual_core = -1;
    REQUIRE(esp_vision_display_media_executor_get_core(executor, &before_core, &actual_core) == ESP_VISION_LIBS_OK);
    REQUIRE(before_core == 1 && actual_core == 1);
    REQUIRE(esp_vision_display_media_executor_rebind_core(&executor, 0) == ESP_VISION_LIBS_BUSY);

    esp_vision_libs_status_t result_status = ESP_VISION_LIBS_BACKEND_ERROR;
    bool quiescent = true;
    REQUIRE(esp_vision_display_media_executor_wait(executor, ticket, 10, &result_status, &quiescent) == ESP_VISION_LIBS_BUSY);
    REQUIRE(result_status == ESP_VISION_LIBS_NOT_INITIALIZED && !quiescent);
    esp_vision_display_media_frame_lease_t returned = {0};
    REQUIRE(esp_vision_display_media_executor_ack(executor, ticket, &returned) == ESP_VISION_LIBS_BUSY);
    REQUIRE(esp_vision_display_media_executor_destroy(executor) == ESP_VISION_LIBS_BUSY);
    REQUIRE(esp_vision_display_media_frame_pool_destroy(pool) == ESP_VISION_LIBS_BUSY);

    release_present(&driver);
    REQUIRE(esp_vision_display_media_executor_wait(executor, ticket, 1000, &result_status, &quiescent) == ESP_VISION_LIBS_OK);
    REQUIRE(result_status == ESP_VISION_LIBS_OK && quiescent);
    REQUIRE(esp_vision_display_media_executor_wait(executor, ticket, 0, &result_status, &quiescent) == ESP_VISION_LIBS_OK);
    REQUIRE(result_status == ESP_VISION_LIBS_OK && quiescent);
    REQUIRE(esp_vision_display_media_executor_ack(executor, ticket, &returned) == ESP_VISION_LIBS_OK);
    REQUIRE(returned.pool == pool);
    esp_vision_libs_image_view_t view = {0};
    REQUIRE(esp_vision_display_media_frame_lease_get_view(&returned, &view) == ESP_VISION_LIBS_OK);
    REQUIRE(data_hash(view.data, view.size_bytes) == expected_hash);
    REQUIRE(esp_vision_display_media_executor_wait(executor, ticket, 0, &result_status, &quiescent) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    REQUIRE(esp_vision_display_media_executor_ack(executor, ticket, NULL) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    REQUIRE(esp_vision_display_media_frame_lease_release(&returned) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_lease_release(&second) == ESP_VISION_LIBS_OK);

    pthread_mutex_lock(&driver.lock);
    const size_t initial_present_calls = driver.present_calls;
    const size_t initial_recover_calls = driver.recover_calls;
    const size_t initial_max_callbacks = driver.max_callbacks_active;
    const int32_t initial_observed_core = driver.observed_core;
    const esp_vision_libs_status_t self_wait_status = driver.callback_self_wait_status;
    const int64_t self_wait_elapsed = driver.callback_self_wait_us;
    pthread_mutex_unlock(&driver.lock);
    REQUIRE(initial_present_calls == 1 && initial_recover_calls == 0);
    REQUIRE(initial_max_callbacks == 1 && initial_observed_core == 1);
    REQUIRE(self_wait_status == ESP_VISION_LIBS_BUSY && self_wait_elapsed < 50000);

    media_test_fail_task_at(1);
    esp_vision_display_media_executor_t previous = executor;
    REQUIRE(esp_vision_display_media_executor_rebind_core(&executor, 0) == ESP_VISION_LIBS_NO_MEMORY);
    REQUIRE(executor == previous);
    REQUIRE(esp_vision_display_media_executor_get_core(executor, &before_core, &actual_core) == ESP_VISION_LIBS_OK);
    REQUIRE(before_core == 1 && actual_core == 1);
    media_test_fail_task_at(0);
    REQUIRE(esp_vision_display_media_executor_rebind_core(&executor, 0) == ESP_VISION_LIBS_OK);
    REQUIRE(executor != previous);
    REQUIRE(esp_vision_display_media_executor_get_core(executor, &before_core, &actual_core) == ESP_VISION_LIBS_OK);
    REQUIRE(before_core == 0 && actual_core == 0);

    const size_t stable_heap_blocks = media_test_heap_live_blocks();
    for (int32_t round = 0; round < 8; ++round) {
        const int32_t target = (round + 1) & 1;
        REQUIRE(esp_vision_display_media_executor_rebind_core(&executor, target) == ESP_VISION_LIBS_OK);
        REQUIRE(esp_vision_display_media_executor_get_core(executor, &before_core, &actual_core) == ESP_VISION_LIBS_OK);
        REQUIRE(before_core == target && actual_core == target);
        REQUIRE(media_test_task_live_count() == 1);
        REQUIRE(media_test_heap_live_blocks() == stable_heap_blocks);
    }

    /* Present error is preserved even though a quiescent frame can be returned. */
    pthread_mutex_lock(&driver.lock);
    driver.present_status = ESP_VISION_LIBS_IO_ERROR;
    driver.present_quiescent = true;
    driver.hold_present = false;
    driver.present_entered = false;
    driver.release_present = false;
    pthread_mutex_unlock(&driver.lock);
    expected_hash = 0;
    lease = make_frame(pool, 0x40, &expected_hash);
    REQUIRE(esp_vision_display_media_executor_submit(executor, &lease, &ticket) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_executor_wait(executor, ticket, 1000, &result_status, &quiescent) == ESP_VISION_LIBS_OK);
    REQUIRE(result_status == ESP_VISION_LIBS_IO_ERROR && quiescent);
    returned = (esp_vision_display_media_frame_lease_t) {
        0
    };
    REQUIRE(esp_vision_display_media_executor_ack(executor, ticket, &returned) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_lease_release(&returned) == ESP_VISION_LIBS_OK);

    /* A non-quiescent present pins bytes across delayed driver reads and recovery. */
    pthread_mutex_lock(&driver.lock);
    driver.present_status = ESP_VISION_LIBS_IO_ERROR;
    driver.present_quiescent = false;
    driver.present_entered = false;
    driver.recover_entered = false;
    driver.recover_status = ESP_VISION_LIBS_BACKEND_ERROR;
    driver.recover_quiescent = false;
    driver.hold_recover = true;
    driver.release_recover = false;
    pthread_mutex_unlock(&driver.lock);
    expected_hash = 0;
    lease = make_frame(pool, 0x60, &expected_hash);
    REQUIRE(esp_vision_display_media_executor_submit(executor, &lease, &ticket) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_executor_wait(executor, ticket, 1000, &result_status, &quiescent) == ESP_VISION_LIBS_OK);
    REQUIRE(result_status == ESP_VISION_LIBS_IO_ERROR && !quiescent);
    REQUIRE(wait_flag(&driver, &driver.present_entered, 1000));

    pthread_mutex_lock(&driver.lock);
    dma_read_context_t read = {driver.last_data, driver.last_capacity, 0};
    pthread_mutex_unlock(&driver.lock);
    pthread_t reader;
    REQUIRE(pthread_create(&reader, NULL, dma_read_after_present, &read) == 0);
    REQUIRE(pthread_join(reader, NULL) == 0);
    REQUIRE(read.hash == expected_hash);

    REQUIRE(esp_vision_display_media_executor_ack(executor, ticket, NULL) == ESP_VISION_LIBS_BUSY);
    REQUIRE(esp_vision_display_media_executor_destroy(executor) == ESP_VISION_LIBS_BUSY);
    REQUIRE(esp_vision_display_media_executor_get_info(executor, &info) == ESP_VISION_LIBS_OK);
    REQUIRE(info.job_quarantined);

    esp_vision_display_media_recovery_id_t recovery_id = 0;
    REQUIRE(esp_vision_display_media_executor_recover(executor, ticket, &recovery_id) == ESP_VISION_LIBS_OK);
    REQUIRE(recovery_id != 0 && wait_flag(&driver, &driver.recover_entered, 1000));
    esp_vision_display_media_recovery_id_t duplicate_id = 99;
    REQUIRE(esp_vision_display_media_executor_recover(executor, ticket, &duplicate_id) == ESP_VISION_LIBS_BUSY);
    REQUIRE(duplicate_id == 0);
    REQUIRE(esp_vision_display_media_executor_wait_recovery(executor, ticket, recovery_id, 5,
                                                            &result_status, &quiescent) == ESP_VISION_LIBS_BUSY);
    REQUIRE(esp_vision_display_media_executor_wait_recovery(executor, ticket, recovery_id, 5,
                                                            &result_status, &quiescent) == ESP_VISION_LIBS_BUSY);
    pthread_mutex_lock(&driver.lock);
    REQUIRE(driver.recover_calls == 1);
    pthread_mutex_unlock(&driver.lock);
    release_recover(&driver);
    REQUIRE(esp_vision_display_media_executor_wait_recovery(executor, ticket, recovery_id, 1000,
                                                            &result_status, &quiescent) == ESP_VISION_LIBS_OK);
    REQUIRE(result_status == ESP_VISION_LIBS_BACKEND_ERROR && !quiescent);
    REQUIRE(esp_vision_display_media_executor_wait(executor, ticket, 0, &result_status, &quiescent) == ESP_VISION_LIBS_OK);
    REQUIRE(result_status == ESP_VISION_LIBS_IO_ERROR && !quiescent);
    REQUIRE(esp_vision_display_media_executor_ack(executor, ticket, NULL) == ESP_VISION_LIBS_BUSY);

    /* A recover request whose private lease fails validation must fail closed:
     * it cannot prove that the prior driver's retained DMA pointer is safe. */
    const esp_vision_display_media_frame_lease_t saved_executor_lease = executor->lease;
    executor->lease.lease_generation ^= 1U;
    pthread_mutex_lock(&driver.lock);
    driver.recover_status = ESP_VISION_LIBS_OK;
    driver.recover_quiescent = true;
    driver.recover_entered = false;
    driver.hold_recover = false;
    pthread_mutex_unlock(&driver.lock);
    esp_vision_display_media_recovery_id_t recovery_id2 = 0;
    REQUIRE(esp_vision_display_media_executor_recover(executor, ticket, &recovery_id2) == ESP_VISION_LIBS_OK);
    REQUIRE(recovery_id2 > recovery_id);
    REQUIRE(esp_vision_display_media_executor_wait_recovery(executor, ticket, recovery_id2, 1000,
                                                            &result_status, &quiescent) == ESP_VISION_LIBS_OK);
    REQUIRE(result_status == ESP_VISION_LIBS_INVALID_ARGUMENT && !quiescent);
    REQUIRE(esp_vision_display_media_executor_ack(executor, ticket, NULL) == ESP_VISION_LIBS_BUSY);
    REQUIRE(esp_vision_display_media_frame_pool_get_info(pool, &pool_info) == ESP_VISION_LIBS_OK);
    REQUIRE(pool_info.active_leases == 1);
    REQUIRE(esp_vision_display_media_frame_pool_destroy(pool) == ESP_VISION_LIBS_BUSY);

    executor->lease = saved_executor_lease;
    esp_vision_display_media_recovery_id_t recovery_id3 = 0;
    REQUIRE(esp_vision_display_media_executor_recover(executor, ticket, &recovery_id3) == ESP_VISION_LIBS_OK);
    REQUIRE(recovery_id3 > recovery_id2);
    REQUIRE(esp_vision_display_media_executor_wait_recovery(executor, ticket, recovery_id3, 1000,
                                                            &result_status, &quiescent) == ESP_VISION_LIBS_OK);
    REQUIRE(result_status == ESP_VISION_LIBS_OK && quiescent);
    REQUIRE(esp_vision_display_media_executor_wait(executor, ticket, 0, &result_status, &quiescent) == ESP_VISION_LIBS_OK);
    REQUIRE(result_status == ESP_VISION_LIBS_IO_ERROR && !quiescent);
    returned = (esp_vision_display_media_frame_lease_t) {
        0
    };
    REQUIRE(esp_vision_display_media_executor_ack(executor, ticket, &returned) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_lease_release(&returned) == ESP_VISION_LIBS_OK);
    pthread_mutex_lock(&driver.lock);
    REQUIRE(driver.recover_calls == 2 && driver.max_callbacks_active == 1);
    pthread_mutex_unlock(&driver.lock);

    /* Unacknowledged jobs must not start shutdown; idle shutdown waits for the
     * worker to reach the actual suspended state before freeing static memory. */
    lease = make_frame(pool, 0xa0, &expected_hash);
    pthread_mutex_lock(&driver.lock);
    driver.present_status = ESP_VISION_LIBS_OK;
    driver.present_quiescent = true;
    driver.hold_present = false;
    driver.present_entered = false;
    pthread_mutex_unlock(&driver.lock);
    REQUIRE(esp_vision_display_media_executor_submit(executor, &lease, &ticket) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_executor_wait(executor, ticket, 1000, &result_status, &quiescent) == ESP_VISION_LIBS_OK);
    REQUIRE(result_status == ESP_VISION_LIBS_OK && quiescent);
    REQUIRE(esp_vision_display_media_executor_destroy(executor) == ESP_VISION_LIBS_BUSY);
    returned = (esp_vision_display_media_frame_lease_t) {
        0
    };
    REQUIRE(esp_vision_display_media_executor_ack(executor, ticket, &returned) == ESP_VISION_LIBS_OK);
    REQUIRE(esp_vision_display_media_frame_lease_release(&returned) == ESP_VISION_LIBS_OK);

    uint64_t closing_hash = 0;
    esp_vision_display_media_frame_lease_t closing_lease = make_frame(pool, 0xc0, &closing_hash);
    const size_t deletes_before = media_test_task_delete_calls();
    const size_t heap_before = media_test_heap_live_blocks();
    media_test_hold_before_suspend(true);
    REQUIRE(esp_vision_display_media_executor_destroy(executor) == ESP_VISION_LIBS_BUSY);
    REQUIRE(media_test_wait_before_suspend(1000));
    REQUIRE(media_test_last_task_state() != eSuspended);
    REQUIRE(esp_vision_display_media_executor_destroy(executor) == ESP_VISION_LIBS_BUSY);
    REQUIRE(media_test_task_delete_calls() == deletes_before);
    REQUIRE(media_test_heap_live_blocks() == heap_before);
    REQUIRE(esp_vision_display_media_executor_submit(executor, &closing_lease, &ticket) == ESP_VISION_LIBS_BUSY);
    REQUIRE(closing_lease.pool == pool && ticket == 0);
    REQUIRE(esp_vision_display_media_frame_lease_release(&closing_lease) == ESP_VISION_LIBS_OK);
    media_test_release_suspend();

    for (uint32_t attempt = 0; attempt < 100 && media_test_last_task_state() != eSuspended; ++attempt) {
        struct timespec delay = {.tv_sec = 0, .tv_nsec = 1000000L};
        nanosleep(&delay, NULL);
    }
    REQUIRE(media_test_last_task_state() == eSuspended);
    REQUIRE(esp_vision_display_media_executor_destroy(executor) == ESP_VISION_LIBS_OK);
    REQUIRE(media_test_task_live_count() == 0);
    REQUIRE(media_test_semaphore_live_count() == 2); /* Pool mutex and availability semaphore remain. */
    REQUIRE(esp_vision_display_media_frame_pool_destroy(pool) == ESP_VISION_LIBS_OK);
    REQUIRE(media_test_heap_live_blocks() == 0 && media_test_semaphore_live_count() == 0);
    driver_deinit(&driver);
    return 0;
}

int main(void)
{
    if (test_executor_creation_failures() || test_submit_wait_ack_and_core()) {
        return 1;
    }
    puts("ESP_VISION_DISPLAY_MEDIA_EXECUTOR_PASS");
    return 0;
}
