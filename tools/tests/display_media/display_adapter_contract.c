/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#define _POSIX_C_SOURCE 200809L
#include "display.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_timer.h"
#include "esp_vision_libs/image/codec.h"
#include "esp_vision_libs/image/draw.h"
#include "display_media.h"
#include "host_runtime.h"
#include "ev_memory.h"
#include <stdlib.h>

#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define TEST_WIDTH 8
#define TEST_HEIGHT 4
#define TEST_BYTES (TEST_WIDTH * TEST_HEIGHT * 2)

#define REQUIRE(expression) do { \
    if (!(expression)) { \
        fprintf(stderr, "DISPLAY_MEDIA_ADAPTER_FAIL %s:%d: %s\n", __FILE__, __LINE__, #expression); \
        return 1; \
    } \
} while (0)

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    esp_err_t draw_status;
    esp_err_t tx_status;
    uint32_t tx_delay_ms;
    bool hold_tx;
    bool tx_entered;
    bool release_tx;
    uint8_t captured[TEST_BYTES];
    size_t draw_calls;
    size_t tx_calls;
    size_t panel_init_calls;
    size_t panel_deinit_calls;
    size_t context_create_calls;
    size_t context_destroy_calls;
} adapter_state_t;

static adapter_state_t state = {
    .lock = PTHREAD_MUTEX_INITIALIZER,
    .changed = PTHREAD_COND_INITIALIZER,
    .draw_status = ESP_OK,
    .tx_status = ESP_OK,
};
static int fake_panel;
static int fake_io;
static int fake_context_storage;
static esp_err_t deinit_result;
static int64_t deinit_elapsed_us;

static void sleep_ms(uint32_t ms)
{
    struct timespec duration = {
        .tv_sec = (time_t)(ms / 1000U),
        .tv_nsec = (long)(ms % 1000U) * 1000000L,
    };
    nanosleep(&duration, NULL);
}

static bool wait_for_tx(uint32_t timeout_ms)
{
    struct timespec deadline;
    assert(clock_gettime(CLOCK_REALTIME, &deadline) == 0);
    uint64_t ns = (uint64_t)deadline.tv_nsec + (uint64_t)timeout_ms * 1000000ULL;
    deadline.tv_sec += (time_t)(ns / 1000000000ULL);
    deadline.tv_nsec = (long)(ns % 1000000000ULL);
    pthread_mutex_lock(&state.lock);
    while (!state.tx_entered) {
        if (pthread_cond_timedwait(&state.changed, &state.lock, &deadline) != 0) {
            pthread_mutex_unlock(&state.lock);
            return false;
        }
    }
    pthread_mutex_unlock(&state.lock);
    return true;
}

static void *deinit_thread(void *unused)
{
    (void)unused;
    int64_t start = esp_timer_get_time();
    deinit_result = esp_vision_display_deinit();
    deinit_elapsed_us = esp_timer_get_time() - start;
    return NULL;
}

esp_err_t esp_vision_board_display_backlight_init(void)
{
    return ESP_OK;
}

void esp_vision_board_display_set_backlight(uint32_t level)
{
    (void)level;
}

esp_err_t esp_vision_board_display_init_panel(uint32_t width,
                                              uint32_t height,
                                              esp_lcd_panel_io_handle_t *io,
                                              esp_lcd_panel_handle_t *panel)
{
    assert(width == TEST_WIDTH && height == TEST_HEIGHT && io && panel);
    pthread_mutex_lock(&state.lock);
    ++state.panel_init_calls;
    pthread_mutex_unlock(&state.lock);
    *io = &fake_io;
    *panel = &fake_panel;
    return ESP_OK;
}

void esp_vision_board_display_deinit_panel(esp_lcd_panel_io_handle_t io,
                                           esp_lcd_panel_handle_t panel)
{
    assert(io == &fake_io && panel == &fake_panel);
    pthread_mutex_lock(&state.lock);
    ++state.panel_deinit_calls;
    pthread_mutex_unlock(&state.lock);
}

esp_err_t esp_lcd_panel_disp_on_off(esp_lcd_panel_handle_t panel, bool on)
{
    assert(panel == &fake_panel);
    (void)on;
    return ESP_OK;
}

esp_err_t esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t panel,
                                    int x_start,
                                    int y_start,
                                    int x_end,
                                    int y_end,
                                    const void *data)
{
    assert(panel == &fake_panel);
    assert(x_start == 0 && y_start == 0 && x_end == TEST_WIDTH && y_end == TEST_HEIGHT);
    assert(data != NULL);
    pthread_mutex_lock(&state.lock);
    memcpy(state.captured, data, sizeof(state.captured));
    ++state.draw_calls;
    esp_err_t result = state.draw_status;
    pthread_mutex_unlock(&state.lock);
    return result;
}

esp_err_t esp_lcd_panel_io_tx_param(esp_lcd_panel_io_handle_t io,
                                    int command,
                                    const void *data,
                                    size_t size)
{
    assert(io == &fake_io && command == -1 && data == NULL && size == 0);
    pthread_mutex_lock(&state.lock);
    ++state.tx_calls;
    state.tx_entered = true;
    pthread_cond_broadcast(&state.changed);
    while (state.hold_tx && !state.release_tx) {
        pthread_cond_wait(&state.changed, &state.lock);
    }
    esp_err_t result = state.tx_status;
    uint32_t delay = state.tx_delay_ms;
    state.tx_delay_ms = 0;
    pthread_mutex_unlock(&state.lock);
    if (delay) {
        sleep_ms(delay);
    }
    return result;
}

esp_vision_libs_status_t esp_vision_libs_context_create(
    const esp_vision_libs_context_config_t *config,
    esp_vision_libs_context_t *out)
{
    assert(config && out && config->workspace_psram_bytes > 0);
    pthread_mutex_lock(&state.lock);
    ++state.context_create_calls;
    pthread_mutex_unlock(&state.lock);
    *out = (esp_vision_libs_context_t)&fake_context_storage;
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_libs_context_destroy(esp_vision_libs_context_t *context)
{
    assert(*context == (esp_vision_libs_context_t)&fake_context_storage);
    pthread_mutex_lock(&state.lock);
    *context = NULL;
    ++state.context_destroy_calls;
    pthread_mutex_unlock(&state.lock);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_libs_draw_image(
    esp_vision_libs_context_t context,
    esp_vision_libs_image_buffer_t *destination,
    const esp_vision_libs_operand_t *source,
    esp_vision_libs_point_t position,
    const esp_vision_libs_rect_t *source_roi,
    const esp_vision_libs_transform_config_t *config)
{
    assert(context == (esp_vision_libs_context_t)&fake_context_storage);
    assert(destination && source && source->kind == ESP_VISION_LIBS_OPERAND_IMAGE && source->image);
    assert(position.x == 0 && position.y == 0 && source_roi && config->black_background);
    assert(destination->capacity_bytes >= source->image->size_bytes);
    memcpy(destination->data, source->image->data, source->image->size_bytes);
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_libs_image_decode(
    esp_vision_libs_context_t context,
    esp_vision_libs_bytes_view_t source,
    const esp_vision_libs_decode_config_t *config,
    esp_vision_libs_image_buffer_t *destination)
{
    (void)context;
    (void)source;
    (void)config;
    (void)destination;
    return ESP_VISION_LIBS_UNSUPPORTED;
}

size_t heap_caps_get_free_size(uint32_t caps)
{
    (void)caps;
    return 1024 * 1024;
}

void *esp_vision_memory_malloc(size_t size, uint32_t caps)
{
    (void)caps;
    return malloc(size);
}

esp_vision_libs_status_t esp_vision_libs_image_buffer_as_view(const esp_vision_libs_image_buffer_t *buffer,
                                                              size_t size, esp_vision_libs_image_view_t *out)
{
    (void)buffer;
    (void)size;
    (void)out;
    abort();
}

static esp_vision_image_source_t make_source(uint8_t *pixels)
{
    return (esp_vision_image_source_t) {
        .raw = {.width = TEST_WIDTH, .height = TEST_HEIGHT, .stride_bytes = TEST_WIDTH * 2,
                .format = ESP_VISION_LIBS_RGB565_LE, .data = pixels, .size_bytes = TEST_BYTES
               }
    };
}

static int test_init_failure_and_retry(void)
{
    esp_vision_display_init0();
    pthread_mutex_lock(&state.lock);
    state.draw_status = ESP_FAIL;
    state.tx_status = ESP_OK;
    pthread_mutex_unlock(&state.lock);

    REQUIRE(esp_vision_display_init(TEST_WIDTH, TEST_HEIGHT, 100, 0) == ESP_FAIL);
    REQUIRE(!esp_vision_display_has_native_resources());
    REQUIRE(!esp_vision_display_is_ready());
    REQUIRE(media_test_heap_live_blocks() == 0);
    REQUIRE(media_test_semaphore_live_count() == 0);

    pthread_mutex_lock(&state.lock);
    state.draw_status = ESP_OK;
    size_t panel_init_before = state.panel_init_calls;
    size_t panel_deinit_before = state.panel_deinit_calls;
    pthread_mutex_unlock(&state.lock);
    REQUIRE(esp_vision_display_init(TEST_WIDTH, TEST_HEIGHT, 100, 0) == ESP_OK);
    REQUIRE(esp_vision_display_is_ready());
    pthread_mutex_lock(&state.lock);
    REQUIRE(state.panel_init_calls == panel_init_before + 1);
    REQUIRE(state.panel_deinit_calls == panel_deinit_before);
    pthread_mutex_unlock(&state.lock);
    return 0;
}

static int test_capture_preserves_pending_ticket(void)
{
    uint8_t pixels[TEST_BYTES];
    memset(pixels, 0x37, sizeof(pixels));
    esp_vision_image_source_t source = make_source(pixels);
    esp_vision_display_ticket_t ticket = 0;
    esp_vision_libs_image_view_t frame = {0};

    REQUIRE(esp_vision_display_write_async(&source, NULL, &ticket) == ESP_OK);
    REQUIRE(esp_vision_display_get_frame(&frame) == ESP_OK);
    REQUIRE(frame.size_bytes == TEST_BYTES && memcmp(frame.data, pixels, TEST_BYTES) == 0);
    REQUIRE(esp_vision_display_get_frame(&frame) == ESP_OK);
    esp_vision_display_ticket_t other = 0;
    REQUIRE(esp_vision_display_write_async(&source, NULL, &other) == ESP_ERR_INVALID_STATE);
    REQUIRE(esp_vision_display_wait(ticket, 0) == ESP_OK);
    REQUIRE(esp_vision_display_wait(ticket, 0) == ESP_ERR_INVALID_ARG);

    pthread_mutex_lock(&state.lock);
    state.draw_status = ESP_FAIL;
    pthread_mutex_unlock(&state.lock);
    memset(pixels, 0x91, sizeof(pixels));
    REQUIRE(esp_vision_display_write_async(&source, NULL, &ticket) == ESP_OK);
    REQUIRE(esp_vision_display_get_frame(&frame) == ESP_FAIL);
    REQUIRE(esp_vision_display_flush(0) == ESP_FAIL);
    REQUIRE(esp_vision_display_flush(0) == ESP_OK);
    REQUIRE(esp_vision_display_get_frame(&frame) == ESP_OK);
    REQUIRE(((const uint8_t *)frame.data)[0] == 0x37);
    pthread_mutex_lock(&state.lock);
    state.draw_status = ESP_OK;
    pthread_mutex_unlock(&state.lock);
    return 0;
}

static int test_last_success_survives_error_and_closing_reinit(void)
{
    uint8_t original[TEST_BYTES];
    uint8_t replacement[TEST_BYTES];
    for (size_t i = 0; i < TEST_BYTES; ++i) {
        original[i] = (uint8_t)(i * 3U + 7U);
        replacement[i] = (uint8_t)(0xe0U - i);
    }
    esp_vision_image_source_t source = make_source(original);
    esp_vision_display_ticket_t ticket = 0;
    REQUIRE(esp_vision_display_write_async(&source, NULL, &ticket) == ESP_OK);
    REQUIRE(ticket != 0);
    memset(original, 0xa5, sizeof(original));
    esp_vision_display_ticket_t second_ticket = 99;
    REQUIRE(esp_vision_display_write_async(&source, NULL, &second_ticket) == ESP_ERR_INVALID_STATE);
    REQUIRE(second_ticket == 0);
    REQUIRE(esp_vision_display_wait(ticket, 1000) == ESP_OK);

    pthread_mutex_lock(&state.lock);
    REQUIRE(memcmp(state.captured, replacement, sizeof(replacement)) != 0);
    size_t draw_before_error = state.draw_calls;
    state.tx_status = ESP_FAIL;
    pthread_mutex_unlock(&state.lock);

    source = make_source(replacement);
    REQUIRE(esp_vision_display_write_async(&source, NULL, &ticket) == ESP_OK);
    esp_vision_libs_image_view_t last = {0};
    REQUIRE(esp_vision_display_get_frame(&last) == ESP_FAIL);
    REQUIRE(esp_vision_display_wait(ticket, 1000) == ESP_FAIL);
    pthread_mutex_lock(&state.lock);
    REQUIRE(state.draw_calls == draw_before_error + 1);
    REQUIRE(memcmp(state.captured, replacement, sizeof(replacement)) == 0);
    state.tx_status = ESP_OK;
    state.hold_tx = true;
    state.release_tx = false;
    state.tx_entered = false;
    size_t tx_calls_before_recovery = state.tx_calls;
    pthread_mutex_unlock(&state.lock);
    REQUIRE(esp_vision_display_flush(0) == ESP_ERR_TIMEOUT);
    REQUIRE(wait_for_tx(1000));
    REQUIRE(esp_vision_display_flush(0) == ESP_ERR_TIMEOUT);
    pthread_mutex_lock(&state.lock);
    REQUIRE(state.tx_calls == tx_calls_before_recovery + 1);
    state.release_tx = true;
    state.hold_tx = false;
    pthread_cond_broadcast(&state.changed);
    pthread_mutex_unlock(&state.lock);
    REQUIRE(esp_vision_display_flush(1000) == ESP_FAIL);
    REQUIRE(esp_vision_display_get_frame(&last) == ESP_OK);
    REQUIRE(last.data != NULL && last.size_bytes == TEST_BYTES);
    /* The first frame was captured before the caller changed its source. */
    for (size_t i = 0; i < TEST_BYTES; ++i) {
        REQUIRE(((const uint8_t *)last.data)[i] == (uint8_t)(i * 3U + 7U));
    }

    pthread_mutex_lock(&state.lock);
    size_t panel_init_before = state.panel_init_calls;
    size_t panel_deinit_before = state.panel_deinit_calls;
    pthread_mutex_unlock(&state.lock);
    REQUIRE(esp_vision_display_try_deinit() == ESP_ERR_INVALID_STATE);
    REQUIRE(esp_vision_display_has_native_resources());
    REQUIRE(!esp_vision_display_is_ready());
    REQUIRE(esp_vision_display_init(TEST_WIDTH, TEST_HEIGHT, 100, 0) == ESP_OK);
    pthread_mutex_lock(&state.lock);
    REQUIRE(state.panel_init_calls == panel_init_before + 1);
    REQUIRE(state.panel_deinit_calls == panel_deinit_before + 1);
    pthread_mutex_unlock(&state.lock);
    REQUIRE(esp_vision_display_is_ready());
    for (int32_t core = 1; core >= 0; --core) {
        REQUIRE(esp_vision_display_set_worker_core(core) == ESP_OK);
        esp_vision_display_media_info_t info = {0};
        REQUIRE(esp_vision_display_get_media_info(&info) == ESP_OK);
        REQUIRE(info.configured_core == core && info.worker_core == core);
    }
    return 0;
}

static int test_total_deinit_deadline_and_soft_reset_preservation(void)
{
    uint8_t source_pixels[TEST_BYTES];
    memset(source_pixels, 0x39, sizeof(source_pixels));
    esp_vision_image_source_t source = make_source(source_pixels);
    pthread_mutex_lock(&state.lock);
    state.tx_status = ESP_OK;
    state.tx_delay_ms = 650;
    state.tx_entered = false;
    pthread_mutex_unlock(&state.lock);
    media_test_hold_before_suspend(true);

    esp_vision_display_ticket_t ticket = 0;
    REQUIRE(esp_vision_display_write_async(&source, NULL, &ticket) == ESP_OK);
    REQUIRE(wait_for_tx(1000));
    pthread_t thread;
    REQUIRE(pthread_create(&thread, NULL, deinit_thread, NULL) == 0);
    REQUIRE(pthread_join(thread, NULL) == 0);
    REQUIRE(deinit_result == ESP_ERR_TIMEOUT);
    REQUIRE(deinit_elapsed_us >= 850000 && deinit_elapsed_us < 1250000);
    REQUIRE(esp_vision_display_has_native_resources());
    REQUIRE(!esp_vision_display_is_ready());

    /* init0 must keep ownership when the worker has signaled exit but has not
     * reached eSuspended. Once the gate opens, a later reset can finish. */
    esp_vision_display_init0();
    REQUIRE(esp_vision_display_has_native_resources());
    media_test_release_suspend();
    for (unsigned attempt = 0; attempt < 100 && media_test_last_task_state() != eSuspended; ++attempt) {
        sleep_ms(1);
    }
    REQUIRE(media_test_last_task_state() == eSuspended);
    esp_vision_display_init0();
    REQUIRE(!esp_vision_display_has_native_resources());
    REQUIRE(media_test_heap_live_blocks() == 0);
    REQUIRE(media_test_semaphore_live_count() == 0);
    return 0;
}

int main(void)
{
    media_test_runtime_reset();
    if (test_init_failure_and_retry() ||
            test_capture_preserves_pending_ticket() ||
            test_last_success_survives_error_and_closing_reinit() ||
            test_total_deinit_deadline_and_soft_reset_preservation()) {
        return 1;
    }
    REQUIRE(media_test_task_live_count() == 0);
    puts("ESP_VISION_DISPLAY_MEDIA_ADAPTER_PASS");
    return 0;
}
