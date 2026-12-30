/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "display.h"

#include <string.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <limits.h>

#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "boardconfig.h"
#include "ev_memory.h"
#include <math.h>
#include "esp_vision_libs/image/draw.h"
#include "display_media.h"

#ifdef ESP_VISION_USE_BOARD_MANAGER
#ifdef CONFIG_ESP_BOARD_DEV_LEDC_CTRL_SUPPORT
#include "driver/ledc.h"
#endif
#include "esp_board_manager.h"
#include "esp_board_manager_defs.h"
#include "esp_board_manager_includes.h"
#include "esp_log.h"
#endif

#ifndef ESP_VISION_LCD_WIDTH
#define ESP_VISION_LCD_WIDTH (0)
#endif

#ifndef ESP_VISION_LCD_HEIGHT
#define ESP_VISION_LCD_HEIGHT (0)
#endif

#ifndef ESP_VISION_DISPLAY_DRAW_SYNC_COPY_ON_RETURN
#define ESP_VISION_DISPLAY_DRAW_SYNC_COPY_ON_RETURN (0)
#endif

#ifdef ESP_VISION_USE_BOARD_MANAGER

static bool s_board_display_uses_spi;

#ifdef CONFIG_ESP_BOARD_DEV_LEDC_CTRL_SUPPORT
static const char *TAG = "esp_vision_display";
static bool s_board_backlight_initialized;
#endif
#ifdef CONFIG_ESP_BOARD_DEV_DISPLAY_LCD_SUPPORT
static bool s_board_display_initialized;
#endif

esp_err_t esp_vision_board_display_backlight_init(void)
{
#ifdef CONFIG_ESP_BOARD_DEV_LEDC_CTRL_SUPPORT
    if (s_board_backlight_initialized) {
        return ESP_OK;
    }
    if (!esp_board_manager_check_name(ESP_BOARD_DEVICE_NAME_LCD_BRIGHTNESS)) {
        return ESP_OK;
    }

    esp_err_t ret = esp_board_manager_init_device_by_name(ESP_BOARD_DEVICE_NAME_LCD_BRIGHTNESS);
    if (ret == ESP_OK) {
        s_board_backlight_initialized = true;
    }
    return ret;
#else
    return ESP_OK;
#endif
}

void esp_vision_board_display_set_backlight(uint32_t backlight)
{
#ifdef CONFIG_ESP_BOARD_DEV_LEDC_CTRL_SUPPORT
    periph_ledc_handle_t *ledc = NULL;
    dev_ledc_ctrl_config_t *device_config = NULL;
    periph_ledc_config_t *ledc_config = NULL;

    if (!s_board_backlight_initialized ||
            (esp_board_manager_get_device_handle(ESP_BOARD_DEVICE_NAME_LCD_BRIGHTNESS,
                                                 (void **)&ledc) != ESP_OK) ||
            (ledc == NULL) ||
            (esp_board_manager_get_device_config(ESP_BOARD_DEVICE_NAME_LCD_BRIGHTNESS,
                                                 (void **)&device_config) != ESP_OK) ||
            (device_config == NULL) ||
            (esp_board_manager_get_periph_config(device_config->ledc_name,
                                                 (void **)&ledc_config) != ESP_OK) ||
            (ledc_config == NULL)) {
        return;
    }

    uint32_t max_duty = (1U << (uint32_t)ledc_config->duty_resolution) - 1U;
    uint32_t duty = (backlight * max_duty) / 100U;
    if ((ledc_set_duty(ledc->speed_mode, ledc->channel, duty) != ESP_OK) ||
            (ledc_update_duty(ledc->speed_mode, ledc->channel) != ESP_OK)) {
        ESP_LOGW(TAG, "failed to set LCD backlight");
    }
#else
    (void)backlight;
#endif
}

esp_err_t esp_vision_board_display_init_panel(uint32_t width,
                                              uint32_t height,
                                              esp_lcd_panel_io_handle_t *io_handle,
                                              esp_lcd_panel_handle_t *panel_handle)
{
    if ((io_handle == NULL) || (panel_handle == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }
#ifndef CONFIG_ESP_BOARD_DEV_DISPLAY_LCD_SUPPORT
    (void)width;
    (void)height;
    *io_handle = NULL;
    *panel_handle = NULL;
    return ESP_ERR_NOT_SUPPORTED;
#else
    if ((width != ESP_VISION_LCD_WIDTH) || (height != ESP_VISION_LCD_HEIGHT)) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t ret = esp_board_manager_init_device_by_name(ESP_BOARD_DEVICE_NAME_DISPLAY_LCD);
    if (ret != ESP_OK) {
        goto fail;
    }
    s_board_display_initialized = true;

    dev_display_lcd_config_t *config = NULL;
    ret = esp_board_manager_get_device_config(ESP_BOARD_DEVICE_NAME_DISPLAY_LCD,
                                              (void **)&config);
    if ((ret != ESP_OK) || (config == NULL) || (config->sub_type == NULL)) {
        ret = (ret == ESP_OK) ? ESP_ERR_INVALID_STATE : ret;
        goto fail;
    }
    s_board_display_uses_spi = strcmp(config->sub_type, ESP_BOARD_DEVICE_LCD_SUB_TYPE_SPI) == 0;

    dev_display_lcd_handles_t *display = NULL;
    ret = esp_board_manager_get_device_handle(ESP_BOARD_DEVICE_NAME_DISPLAY_LCD,
                                              (void **)&display);
    if ((ret != ESP_OK) || (display == NULL) || (display->panel_handle == NULL)) {
        ret = (ret == ESP_OK) ? ESP_ERR_INVALID_STATE : ret;
        goto fail;
    }

    *io_handle = display->io_handle;
    *panel_handle = display->panel_handle;
    return ESP_OK;

fail:
    if (s_board_display_initialized) {
        (void)esp_board_manager_deinit_device_by_name(ESP_BOARD_DEVICE_NAME_DISPLAY_LCD);
        s_board_display_initialized = false;
    }
#ifdef CONFIG_ESP_BOARD_DEV_LEDC_CTRL_SUPPORT
    if (s_board_backlight_initialized) {
        (void)esp_board_manager_deinit_device_by_name(ESP_BOARD_DEVICE_NAME_LCD_BRIGHTNESS);
        s_board_backlight_initialized = false;
    }
#endif
    return ret;
#endif
}

void esp_vision_board_display_deinit_panel(esp_lcd_panel_io_handle_t io_handle,
                                           esp_lcd_panel_handle_t panel_handle)
{
    (void)io_handle;

    if (panel_handle != NULL) {
        (void)esp_lcd_panel_disp_on_off(panel_handle, false);
    }
#ifdef CONFIG_ESP_BOARD_DEV_LEDC_CTRL_SUPPORT
    if (s_board_backlight_initialized) {
        esp_vision_board_display_set_backlight(0);
        (void)esp_board_manager_deinit_device_by_name(ESP_BOARD_DEVICE_NAME_LCD_BRIGHTNESS);
        s_board_backlight_initialized = false;
    }
#endif
#ifdef CONFIG_ESP_BOARD_DEV_DISPLAY_LCD_SUPPORT
    if (s_board_display_initialized) {
        (void)esp_board_manager_deinit_device_by_name(ESP_BOARD_DEVICE_NAME_DISPLAY_LCD);
        s_board_display_initialized = false;
    }
#endif
}

#else

esp_err_t esp_vision_board_display_init_panel(uint32_t width,
                                              uint32_t height,
                                              esp_lcd_panel_io_handle_t *io_handle,
                                              esp_lcd_panel_handle_t *panel_handle);
void esp_vision_board_display_deinit_panel(esp_lcd_panel_io_handle_t io_handle,
                                           esp_lcd_panel_handle_t panel_handle);
esp_err_t esp_vision_board_display_backlight_init(void);
void esp_vision_board_display_set_backlight(uint32_t backlight);

#endif

typedef struct {
    bool ready;
    bool frame_valid;
    bool async_supported;
    bool deinitializing;
    bool executor_closing;
    bool pending_ticket_valid;
    bool pending_quarantined;
    bool recovery_pending;
    uint32_t width;
    uint32_t height;
    uint32_t backlight;
    esp_lcd_panel_io_handle_t io_handle;
    esp_lcd_panel_handle_t panel_handle;
    size_t framebuffer_size;
    esp_vision_libs_context_t vision;
    size_t vision_workspace;
    esp_vision_display_media_frame_pool_t frame_pool;
    esp_vision_display_media_executor_t executor;
    esp_vision_display_media_frame_lease_t last_successful_frame;
    esp_vision_display_media_frame_lease_t cleanup_lease;
    bool cleanup_lease_valid;
    esp_vision_display_media_ticket_t media_ticket;
    esp_vision_display_media_recovery_id_t recovery_id;
    esp_vision_display_ticket_t public_ticket;
    esp_vision_libs_status_t present_status;
    atomic_int present_error;
    atomic_bool present_enabled;
} esp_vision_display_context_t;

static esp_vision_display_context_t s_display;
static uint64_t s_display_ticket_serial;

static uint32_t esp_vision_display_clamp_backlight(uint32_t backlight)
{
    return (backlight > 100U) ? 100U : backlight;
}

static esp_err_t esp_vision_display_map_status(esp_vision_libs_status_t status)
{
    switch (status) {
    case ESP_VISION_LIBS_OK:
        return ESP_OK;
    case ESP_VISION_LIBS_INVALID_ARGUMENT:
        return ESP_ERR_INVALID_ARG;
    case ESP_VISION_LIBS_UNSUPPORTED:
        return ESP_ERR_NOT_SUPPORTED;
    case ESP_VISION_LIBS_BUFFER_TOO_SMALL:
    case ESP_VISION_LIBS_NO_MEMORY:
        return ESP_ERR_NO_MEM;
    case ESP_VISION_LIBS_BUSY:
        return ESP_ERR_INVALID_STATE;
    case ESP_VISION_LIBS_NOT_INITIALIZED:
        return ESP_ERR_INVALID_STATE;
    default:
        return ESP_FAIL;
    }
}

static esp_vision_libs_status_t esp_vision_display_map_driver_error(esp_err_t error)
{
    if (error == ESP_OK) {
        return ESP_VISION_LIBS_OK;
    }
    if (error == ESP_ERR_NO_MEM) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    if (error == ESP_ERR_INVALID_ARG || error == ESP_ERR_INVALID_SIZE) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (error == ESP_ERR_NOT_SUPPORTED) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    return ESP_VISION_LIBS_BACKEND_ERROR;
}

static bool esp_vision_display_needs_spi_drain(void)
{
#ifdef ESP_VISION_USE_BOARD_MANAGER
    return s_board_display_uses_spi;
#else
    return s_display.io_handle != NULL;
#endif
}

static bool esp_vision_display_draw_is_quiescent_on_return(void)
{
    return ESP_VISION_DISPLAY_DRAW_SYNC_COPY_ON_RETURN != 0;
}

static esp_err_t esp_vision_display_submit_frame(const void *pixels, bool *quiescent)
{
    esp_err_t draw_error = esp_lcd_panel_draw_bitmap(s_display.panel_handle,
                                                     0, 0, s_display.width, s_display.height, pixels);
    if (esp_vision_display_needs_spi_drain()) {
        // Even a failed draw can leave queued transfers borrowing the pixels.
        esp_err_t drain_error = s_display.io_handle ?
                                esp_lcd_panel_io_tx_param(s_display.io_handle, -1, NULL, 0) : ESP_ERR_INVALID_STATE;
        *quiescent = drain_error == ESP_OK;
        return draw_error == ESP_OK ? drain_error : draw_error;
    }
    *quiescent = esp_vision_display_draw_is_quiescent_on_return();
    return *quiescent ? draw_error : ESP_ERR_NOT_SUPPORTED;
}

static esp_vision_libs_status_t esp_vision_display_present(void *context,
                                                           esp_vision_libs_image_buffer_t *frame,
                                                           bool *quiescent)
{
    (void)context;
    if (quiescent == NULL) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *quiescent = false;
    atomic_store(&s_display.present_error, ESP_OK);
    const bool present_enabled = atomic_load(&s_display.present_enabled);
    if (frame == NULL || frame->data == NULL || frame->width != s_display.width ||
            frame->height != s_display.height || frame->format != ESP_VISION_LIBS_RGB565_LE ||
            frame->stride_bytes != (size_t)s_display.width * sizeof(uint16_t) ||
            !s_display.async_supported || !present_enabled) {
        // The driver was not called, so the submitted pixels are already safe
        // to reclaim even though this job cannot be presented.
        *quiescent = true;
        const bool invalid_frame = frame == NULL || frame->data == NULL;
        const esp_err_t error = invalid_frame ? ESP_ERR_INVALID_ARG :
                                present_enabled ? ESP_ERR_NOT_SUPPORTED : ESP_ERR_INVALID_STATE;
        atomic_store(&s_display.present_error, error);
        return invalid_frame ? ESP_VISION_LIBS_INVALID_ARGUMENT :
               present_enabled ? ESP_VISION_LIBS_UNSUPPORTED : ESP_VISION_LIBS_NOT_INITIALIZED;
    }

    esp_err_t result = esp_vision_display_submit_frame(frame->data, quiescent);
    atomic_store(&s_display.present_error, result);
    return esp_vision_display_map_driver_error(result);
}

static esp_vision_libs_status_t esp_vision_display_recover(void *context,
                                                           esp_vision_libs_image_buffer_t *frame,
                                                           bool *quiescent)
{
    (void)context;
    (void)frame;
    if (quiescent == NULL) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *quiescent = false;
    if (esp_vision_display_needs_spi_drain()) {
        if (s_display.io_handle == NULL) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        esp_err_t error = esp_lcd_panel_io_tx_param(s_display.io_handle, -1, NULL, 0);
        *quiescent = (error == ESP_OK);
        return esp_vision_display_map_driver_error(error);
    }
    if (esp_vision_display_draw_is_quiescent_on_return()) {
        *quiescent = true;
        return ESP_VISION_LIBS_OK;
    }
    return ESP_VISION_LIBS_UNSUPPORTED;
}

static esp_err_t esp_vision_display_create_media(uint32_t width,
                                                 uint32_t height,
                                                 int32_t worker_core)
{
    if (!esp_vision_display_needs_spi_drain() && !esp_vision_display_draw_is_quiescent_on_return()) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if ((size_t)width > SIZE_MAX / sizeof(uint16_t) ||
            (size_t)height > SIZE_MAX / ((size_t)width * sizeof(uint16_t))) {
        return ESP_ERR_INVALID_SIZE;
    }

    esp_vision_display_media_frame_pool_config_t pool_config = ESP_VISION_DISPLAY_MEDIA_FRAME_POOL_CONFIG_INIT;
    pool_config.frame_count = 2;
    pool_config.max_leases = 2;
    pool_config.width = width;
    pool_config.height = height;
    pool_config.stride_bytes = (size_t)width * sizeof(uint16_t);
    pool_config.row_alignment = 1;
    // Direct PSRAM DMA boards and cache-line aligned panel drivers require at
    // least 64-byte base alignment. The rows remain tightly packed for LCD APIs.
    pool_config.buffer_alignment = 64;
    pool_config.format = ESP_VISION_LIBS_RGB565_LE;
    pool_config.memory = ESP_VISION_DISPLAY_MEDIA_MEMORY_PSRAM;
    // Frame storage always stays in PSRAM. PSRAM-backed DMA support is checked
    // by the panel driver from the external pointer; MALLOC_CAP_DMA is not a
    // valid PSRAM heap capability on the supported IDF configuration.
    pool_config.dma_capable = false;
    esp_vision_libs_status_t status = esp_vision_display_media_frame_pool_create(&pool_config, &s_display.frame_pool);
    if (status != ESP_VISION_LIBS_OK) {
        s_display.frame_pool = NULL;
        return esp_vision_display_map_status(status);
    }

    esp_vision_display_media_executor_config_t executor_config = ESP_VISION_DISPLAY_MEDIA_EXECUTOR_CONFIG_INIT;
    executor_config.core_id = worker_core;
    executor_config.task_priority = ESP_VISION_DISPLAY_MEDIA_DEFAULT_PRIORITY;
    executor_config.present = esp_vision_display_present;
    executor_config.recover = esp_vision_display_recover;
    executor_config.context = &s_display;
    status = esp_vision_display_media_executor_create(&executor_config, &s_display.executor);
    if (status != ESP_VISION_LIBS_OK) {
        s_display.executor = NULL;
        (void)esp_vision_display_media_frame_pool_destroy(s_display.frame_pool);
        s_display.frame_pool = NULL;
        return esp_vision_display_map_status(status);
    }
    s_display.async_supported = true;
    return ESP_OK;
}

static esp_err_t esp_vision_display_panel_disp_on_off(bool on)
{
    esp_err_t ret = esp_lcd_panel_disp_on_off(s_display.panel_handle, on);
    return (ret == ESP_ERR_NOT_SUPPORTED) ? ESP_OK : ret;
}

static esp_err_t esp_vision_display_release_lease(esp_vision_display_media_frame_lease_t *lease)
{
    if (lease == NULL || lease->pool == NULL) {
        return ESP_OK;
    }
    return esp_vision_display_map_status(esp_vision_display_media_frame_lease_release(lease));
}

static esp_err_t esp_vision_display_next_public_ticket(esp_vision_display_ticket_t *ticket)
{
    if (ticket == NULL || s_display_ticket_serial >= (uint64_t)LLONG_MAX) {
        return ESP_ERR_NO_MEM;
    }
    *ticket = ++s_display_ticket_serial;
    return ESP_OK;
}

static esp_err_t esp_vision_display_submit_buffer(esp_vision_display_media_frame_lease_t *lease,
                                                  esp_vision_display_ticket_t *ticket)
{
    if (lease == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (ticket == NULL) {
        (void)esp_vision_display_release_lease(lease);
        return ESP_ERR_INVALID_ARG;
    }
    if (s_display.executor == NULL || s_display.pending_ticket_valid || s_display.executor_closing ||
            s_display.deinitializing) {
        (void)esp_vision_display_release_lease(lease);
        return ESP_ERR_INVALID_STATE;
    }
    esp_vision_display_ticket_t public_ticket = 0;
    esp_err_t ret = esp_vision_display_next_public_ticket(&public_ticket);
    if (ret != ESP_OK) {
        (void)esp_vision_display_release_lease(lease);
        return ret;
    }
    esp_vision_libs_status_t status = esp_vision_display_media_frame_lease_seal(lease);
    if (status != ESP_VISION_LIBS_OK) {
        (void)esp_vision_display_release_lease(lease);
        return esp_vision_display_map_status(status);
    }
    esp_vision_display_media_ticket_t media_ticket = 0;
    status = esp_vision_display_media_executor_submit(s_display.executor, lease, &media_ticket);
    if (status != ESP_VISION_LIBS_OK) {
        (void)esp_vision_display_release_lease(lease);
        return esp_vision_display_map_status(status);
    }
    s_display.media_ticket = media_ticket;
    s_display.public_ticket = public_ticket;
    *ticket = public_ticket;
    s_display.pending_ticket_valid = true;
    s_display.pending_quarantined = false;
    s_display.recovery_pending = false;
    s_display.present_status = ESP_VISION_LIBS_BACKEND_ERROR;
    return ESP_OK;
}

static void esp_vision_display_preserve_cleanup_lease(esp_vision_display_media_frame_lease_t *lease)
{
    if (lease != NULL && lease->pool != NULL && !s_display.cleanup_lease_valid) {
        s_display.cleanup_lease = *lease;
        memset(lease, 0, sizeof(*lease));
        s_display.cleanup_lease_valid = true;
        s_display.deinitializing = true;
    }
}

static esp_err_t esp_vision_display_ack_present(esp_vision_libs_status_t present_status)
{
    esp_vision_display_media_frame_lease_t completed = {0};
    esp_vision_libs_status_t status = esp_vision_display_media_executor_ack(s_display.executor,
                                                                            s_display.media_ticket,
                                                                            &completed);
    if (status != ESP_VISION_LIBS_OK) {
        return esp_vision_display_map_status(status);
    }

    esp_err_t reported_error = (esp_err_t)atomic_load(&s_display.present_error);
    s_display.pending_ticket_valid = false;
    s_display.pending_quarantined = false;
    s_display.recovery_pending = false;
    s_display.public_ticket = 0;
    s_display.media_ticket = 0;

    if (present_status == ESP_VISION_LIBS_OK) {
        if (s_display.last_successful_frame.pool != NULL) {
            esp_err_t release_error = esp_vision_display_release_lease(&s_display.last_successful_frame);
            if (release_error != ESP_OK) {
                // Keep the newly returned lease reachable for explicit cleanup;
                // never lose a native slot if a token invariant is violated.
                esp_vision_display_preserve_cleanup_lease(&completed);
                return release_error;
            }
        }
        s_display.last_successful_frame = completed;
        s_display.frame_valid = true;
        return ESP_OK;
    }

    // Failed frames have unspecified pixels. They never replace the stable
    // last-successful frame, even if a later recovery proves them quiescent.
    esp_err_t release_error = esp_vision_display_release_lease(&completed);
    if (release_error != ESP_OK) {
        esp_vision_display_preserve_cleanup_lease(&completed);
        return release_error;
    }
    return reported_error != ESP_OK ? reported_error : esp_vision_display_map_status(present_status);
}

static esp_err_t esp_vision_display_wait_pending(uint32_t timeout_ms, esp_vision_libs_image_view_t *capture)
{
    if (!s_display.pending_ticket_valid) {
        return ESP_OK;
    }
    if (s_display.executor == NULL || s_display.executor_closing) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_vision_libs_status_t present_status = s_display.present_status;
    bool quiescent = false;
    esp_vision_libs_status_t status = esp_vision_display_media_executor_wait(s_display.executor,
                                                                             s_display.media_ticket,
                                                                             timeout_ms,
                                                                             &present_status,
                                                                             &quiescent);
    if (status == ESP_VISION_LIBS_BUSY) {
        return ESP_ERR_TIMEOUT;
    }
    if (status != ESP_VISION_LIBS_OK) {
        return esp_vision_display_map_status(status);
    }
    if (capture != NULL) {
        // A VM debug hook can capture between write_async() and wait(). Leave
        // acknowledgement, driver errors and DMA recovery to the ticket owner.
        if (present_status != ESP_VISION_LIBS_OK) {
            esp_err_t error = (esp_err_t)atomic_load(&s_display.present_error);
            return error != ESP_OK ? error : esp_vision_display_map_status(present_status);
        }
        status = esp_vision_display_media_executor_get_view(s_display.executor, s_display.media_ticket, capture);
        return esp_vision_display_map_status(status);
    }
    s_display.present_status = present_status;
    if (!quiescent) {
        s_display.pending_quarantined = true;
        if (present_status != ESP_VISION_LIBS_OK) {
            esp_err_t reported_error = (esp_err_t)atomic_load(&s_display.present_error);
            return reported_error != ESP_OK ? reported_error : esp_vision_display_map_status(present_status);
        }
        return ESP_ERR_INVALID_STATE;
    }
    return esp_vision_display_ack_present(present_status);
}

static esp_err_t esp_vision_display_recover_pending(uint32_t timeout_ms)
{
    if (!s_display.pending_ticket_valid || !s_display.pending_quarantined || s_display.executor == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_display.recovery_pending) {
        esp_vision_libs_status_t status = esp_vision_display_media_executor_recover(s_display.executor,
                                                                                    s_display.media_ticket,
                                                                                    &s_display.recovery_id);
        if (status != ESP_VISION_LIBS_OK) {
            return esp_vision_display_map_status(status);
        }
        s_display.recovery_pending = true;
    }

    esp_vision_libs_status_t recovery_status = ESP_VISION_LIBS_BACKEND_ERROR;
    bool quiescent = false;
    esp_vision_libs_status_t status = esp_vision_display_media_executor_wait_recovery(
                                          s_display.executor, s_display.media_ticket, s_display.recovery_id,
                                          timeout_ms, &recovery_status, &quiescent);
    if (status == ESP_VISION_LIBS_BUSY) {
        return ESP_ERR_TIMEOUT;
    }
    if (status != ESP_VISION_LIBS_OK) {
        s_display.recovery_pending = false;
        return esp_vision_display_map_status(status);
    }
    if (!quiescent) {
        s_display.recovery_pending = false;
        esp_err_t reported_error = (esp_err_t)atomic_load(&s_display.present_error);
        return reported_error != ESP_OK ? reported_error : esp_vision_display_map_status(recovery_status);
    }
    // Recovery only establishes safe ownership. It does not replace the
    // original presentation result or publish a failed frame.
    return esp_vision_display_ack_present(s_display.present_status);
}

static esp_err_t esp_vision_display_submit_pixels(const void *pixels,
                                                  size_t size_bytes,
                                                  esp_vision_display_ticket_t *ticket)
{
    if (!s_display.ready || s_display.frame_pool == NULL || s_display.executor == NULL ||
            s_display.deinitializing || s_display.executor_closing) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_display.pending_ticket_valid) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_vision_display_media_frame_lease_t lease = {0};
    esp_vision_libs_status_t status = esp_vision_display_media_frame_pool_acquire(s_display.frame_pool, 0, &lease);
    if (status != ESP_VISION_LIBS_OK) {
        return esp_vision_display_map_status(status);
    }
    esp_vision_libs_image_buffer_t buffer = {0};
    status = esp_vision_display_media_frame_lease_get_buffer(&lease, &buffer);
    if (status != ESP_VISION_LIBS_OK) {
        (void)esp_vision_display_release_lease(&lease);
        return esp_vision_display_map_status(status);
    }
    if (buffer.data == NULL || buffer.capacity_bytes < size_bytes || buffer.width != s_display.width ||
            buffer.height != s_display.height || buffer.stride_bytes != (size_t)s_display.width * 2) {
        (void)esp_vision_display_release_lease(&lease);
        return ESP_ERR_INVALID_SIZE;
    }
    if (pixels != NULL) {
        memcpy(buffer.data, pixels, size_bytes);
    } else {
        memset(buffer.data, 0, size_bytes);
    }
    return esp_vision_display_submit_buffer(&lease, ticket);
}

esp_err_t esp_vision_display_wait(esp_vision_display_ticket_t ticket, uint32_t timeout_ms)
{
    if (ticket == 0 || !s_display.pending_ticket_valid || ticket != s_display.public_ticket) {
        return ESP_ERR_INVALID_ARG;
    }
    return esp_vision_display_wait_pending(timeout_ms, NULL);
}

esp_err_t esp_vision_display_flush(uint32_t timeout_ms)
{
    if (!s_display.pending_ticket_valid) {
        return ESP_OK;
    }
    const int64_t start_us = esp_timer_get_time();
    esp_err_t ret;
    if (s_display.pending_quarantined) {
        ret = esp_vision_display_recover_pending(timeout_ms);
    } else {
        ret = esp_vision_display_wait_pending(timeout_ms, NULL);
        if (!s_display.pending_ticket_valid || ret == ESP_ERR_TIMEOUT || !s_display.pending_quarantined) {
            return ret;
        }
        if (timeout_ms != ESP_VISION_DISPLAY_WAIT_FOREVER) {
            const uint64_t elapsed_ms = (uint64_t)(esp_timer_get_time() - start_us) / 1000U;
            timeout_ms = elapsed_ms >= timeout_ms ? 0 : timeout_ms - (uint32_t)elapsed_ms;
        }
        ret = esp_vision_display_recover_pending(timeout_ms);
    }
    return ret;
}

esp_err_t esp_vision_display_set_worker_core(int32_t core_id)
{
    if (!s_display.ready || s_display.executor == NULL || s_display.deinitializing ||
            s_display.executor_closing || s_display.pending_ticket_valid) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_vision_display_media_executor_info_t info = {0};
    esp_vision_libs_status_t status = esp_vision_display_media_executor_get_info(s_display.executor, &info);
    if (status != ESP_VISION_LIBS_OK) {
        return esp_vision_display_map_status(status);
    }
    if (info.configured_core == core_id) {
        return ESP_OK;
    }
    return esp_vision_display_map_status(
               esp_vision_display_media_executor_rebind_core(&s_display.executor, core_id));
}

esp_err_t esp_vision_display_get_media_info(esp_vision_display_media_info_t *info)
{
    if (info == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_display.frame_pool == NULL || s_display.executor == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_vision_display_media_frame_pool_info_t pool_info = {0};
    esp_vision_display_media_executor_info_t executor_info = {0};
    esp_vision_libs_status_t status = esp_vision_display_media_frame_pool_get_info(s_display.frame_pool,
                                                                                   &pool_info);
    if (status != ESP_VISION_LIBS_OK) {
        return esp_vision_display_map_status(status);
    }
    status = esp_vision_display_media_executor_get_info(s_display.executor, &executor_info);
    if (status != ESP_VISION_LIBS_OK) {
        return esp_vision_display_map_status(status);
    }
    *info = (esp_vision_display_media_info_t) {
        .configured_core = executor_info.configured_core,
        .worker_core = executor_info.worker_core,
        .task_stack_bytes = executor_info.task_stack_bytes,
        .stack_high_water_bytes = executor_info.stack_high_water_bytes,
        .task_priority = executor_info.task_priority,
        .frame_count = pool_info.frame_count,
        .frame_storage_bytes = pool_info.frame_storage_bytes,
        .active_leases = pool_info.active_leases,
        .job_active = executor_info.job_active,
        .job_quarantined = executor_info.job_quarantined,
    };
    return ESP_OK;
}

bool esp_vision_display_has_native_resources(void)
{
    return s_display.ready || s_display.panel_handle != NULL || s_display.io_handle != NULL ||
           s_display.executor != NULL || s_display.frame_pool != NULL || s_display.vision != NULL ||
           s_display.last_successful_frame.pool != NULL || s_display.cleanup_lease_valid ||
           s_display.pending_ticket_valid;
}

static esp_err_t esp_vision_display_deinit_internal(bool blocking)
{
    const int64_t deadline_us = esp_timer_get_time() + INT64_C(1000000);
    esp_err_t first_error = ESP_OK;
    if (!esp_vision_display_has_native_resources()) {
        return ESP_OK;
    }
    s_display.deinitializing = true;
    if (s_display.pending_ticket_valid) {
        uint32_t timeout_ms = 0;
        if (blocking) {
            const int64_t remaining_us = deadline_us - esp_timer_get_time();
            timeout_ms = remaining_us > 0 ? (uint32_t)((remaining_us + 999) / 1000) : 0;
        }
        esp_err_t ret = esp_vision_display_flush(timeout_ms);
        if (s_display.pending_ticket_valid) {
            return (ret == ESP_OK) ? ESP_ERR_INVALID_STATE : ret;
        }
        if (ret != ESP_OK) {
            first_error = ret;
        }
    }

    if (s_display.last_successful_frame.pool != NULL) {
        esp_err_t ret = esp_vision_display_release_lease(&s_display.last_successful_frame);
        if (ret != ESP_OK) {
            s_display.frame_valid = false;
            return ret;
        }
    }
    if (s_display.cleanup_lease_valid) {
        esp_err_t ret = esp_vision_display_release_lease(&s_display.cleanup_lease);
        if (ret != ESP_OK) {
            return ret;
        }
        s_display.cleanup_lease_valid = false;
    }
    s_display.frame_valid = false;

    if (s_display.executor != NULL) {
        if (!blocking) {
            esp_vision_libs_status_t status = esp_vision_display_media_executor_destroy(s_display.executor);
            if (status == ESP_VISION_LIBS_OK) {
                s_display.executor = NULL;
                s_display.executor_closing = false;
            } else if (status == ESP_VISION_LIBS_BUSY) {
                s_display.executor_closing = true;
                return ESP_ERR_INVALID_STATE;
            } else {
                return esp_vision_display_map_status(status);
            }
        } else {
            for (;;) {
                esp_vision_libs_status_t status = esp_vision_display_media_executor_destroy(s_display.executor);
                if (status == ESP_VISION_LIBS_OK) {
                    s_display.executor = NULL;
                    s_display.executor_closing = false;
                    break;
                }
                if (status != ESP_VISION_LIBS_BUSY) {
                    return esp_vision_display_map_status(status);
                }
                s_display.executor_closing = true;
                if (esp_timer_get_time() >= deadline_us) {
                    return ESP_ERR_TIMEOUT;
                }
                TickType_t delay = pdMS_TO_TICKS(1);
                vTaskDelay(delay ? delay : 1);
            }
        }
    }

    if (s_display.frame_pool != NULL) {
        esp_vision_libs_status_t status = esp_vision_display_media_frame_pool_destroy(s_display.frame_pool);
        if (status != ESP_VISION_LIBS_OK) {
            return esp_vision_display_map_status(status);
        }
        s_display.frame_pool = NULL;
    }
    if (s_display.vision != NULL) {
        esp_vision_libs_status_t status = esp_vision_libs_context_destroy(&s_display.vision);
        if (status != ESP_VISION_LIBS_OK) {
            return esp_vision_display_map_status(status);
        }
        s_display.vision = NULL;
        s_display.vision_workspace = 0;
    }
    if ((s_display.panel_handle != NULL) || (s_display.io_handle != NULL)) {
        esp_vision_board_display_deinit_panel(s_display.io_handle, s_display.panel_handle);
        s_display.panel_handle = NULL;
        s_display.io_handle = NULL;
    }
    s_display.ready = false;
    s_display.async_supported = false;
    atomic_store(&s_display.present_enabled, false);
    s_display.deinitializing = false;
    s_display.executor_closing = false;
    s_display.width = 0;
    s_display.height = 0;
    s_display.framebuffer_size = 0;
    s_display.backlight = 0;
#ifdef ESP_VISION_USE_BOARD_MANAGER
    s_board_display_uses_spi = false;
#endif
    return first_error;
}

esp_err_t esp_vision_display_try_deinit(void)
{
    return esp_vision_display_deinit_internal(false);
}

esp_err_t esp_vision_display_deinit(void)
{
    return esp_vision_display_deinit_internal(true);
}

void esp_vision_display_init0(void)
{
    (void)esp_vision_display_deinit();
    if (esp_vision_display_has_native_resources()) {
        // A worker or DMA lease could not yet be reclaimed. Keep every native
        // handle reachable across the VM reset instead of erasing ownership.
        atomic_store(&s_display.present_enabled, false);
        s_display.deinitializing = true;
        return;
    }
    memset(&s_display, 0, sizeof(s_display));
    atomic_init(&s_display.present_error, ESP_OK);
    atomic_init(&s_display.present_enabled, false);
#ifdef ESP_VISION_USE_BOARD_MANAGER
    s_board_display_uses_spi = false;
#endif
}

uint32_t esp_vision_display_get_default_width(void)
{
    return ESP_VISION_LCD_WIDTH;
}

uint32_t esp_vision_display_get_default_height(void)
{
    return ESP_VISION_LCD_HEIGHT;
}

esp_err_t esp_vision_display_init(uint32_t width, uint32_t height, uint32_t backlight,
                                  int32_t worker_core)
{
    if (width == 0) {
        width = ESP_VISION_LCD_WIDTH;
    }
    if (height == 0) {
        height = ESP_VISION_LCD_HEIGHT;
    }
    if ((width == 0) || (height == 0)) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (s_display.ready && !s_display.deinitializing && !s_display.executor_closing &&
            (s_display.width == width) && (s_display.height == height)) {
        esp_err_t ret = esp_vision_display_flush(ESP_VISION_DISPLAY_WAIT_FOREVER);
        if (ret != ESP_OK) {
            return ret;
        }
        esp_vision_display_media_executor_info_t info = {0};
        esp_vision_libs_status_t status = esp_vision_display_media_executor_get_info(s_display.executor, &info);
        if (status != ESP_VISION_LIBS_OK) {
            return esp_vision_display_map_status(status);
        }
        if (info.configured_core != worker_core) {
            ret = esp_vision_display_set_worker_core(worker_core);
            if (ret != ESP_OK) {
                return ret;
            }
        }
        return esp_vision_display_set_backlight(backlight);
    }
    if (esp_vision_display_has_native_resources()) {
        esp_err_t cleanup = esp_vision_display_deinit();
        if (esp_vision_display_has_native_resources()) {
            return (cleanup == ESP_OK) ? ESP_ERR_INVALID_STATE : cleanup;
        }
        if (cleanup != ESP_OK) {
            return cleanup;
        }
    }

    if ((size_t)width > SIZE_MAX / sizeof(uint16_t) ||
            (size_t)height > SIZE_MAX / ((size_t)width * sizeof(uint16_t))) {
        return ESP_ERR_INVALID_SIZE;
    }
    s_display.width = width;
    s_display.height = height;
    s_display.framebuffer_size = (size_t)width * height * sizeof(uint16_t);
    esp_err_t ret = esp_vision_board_display_backlight_init();
    if (ret != ESP_OK) {
        goto fail;
    }

    ret = esp_vision_board_display_init_panel(width, height, &s_display.io_handle, &s_display.panel_handle);
    if (ret != ESP_OK) {
        goto fail;
    }

    s_display.ready = true;
    s_display.backlight = esp_vision_display_clamp_backlight(backlight);
    esp_vision_board_display_set_backlight(s_display.backlight);
    s_display.async_supported = (esp_vision_display_needs_spi_drain() && s_display.io_handle != NULL) ||
                                esp_vision_display_draw_is_quiescent_on_return();
    if (!s_display.async_supported) {
        ret = ESP_ERR_NOT_SUPPORTED;
        goto fail;
    }

    ret = esp_vision_display_create_media(width, height, worker_core);
    if (ret != ESP_OK) {
        goto fail;
    }
    atomic_store(&s_display.present_enabled, true);
    ret = esp_vision_display_clear(false);
    if (ret != ESP_OK) {
        goto fail;
    }
    return ESP_OK;

fail: {
        esp_err_t cleanup = esp_vision_display_deinit();
        if (cleanup != ESP_OK && esp_vision_display_has_native_resources()) {
            return cleanup;
        }
    }
    return ret;
}

bool esp_vision_display_is_ready(void)
{
    return s_display.ready && !s_display.deinitializing && !s_display.executor_closing;
}

esp_err_t esp_vision_display_get_frame(esp_vision_libs_image_view_t *frame)
{
    if (frame == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if ((ESP_VISION_LCD_WIDTH == 0) || (ESP_VISION_LCD_HEIGHT == 0)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (!esp_vision_display_is_ready()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_display.pending_ticket_valid) {
        return esp_vision_display_wait_pending(ESP_VISION_DISPLAY_WAIT_FOREVER, frame);
    }
    if (!s_display.frame_valid || s_display.last_successful_frame.pool == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_vision_libs_image_view_t view = {0};
    esp_vision_libs_status_t status = esp_vision_display_media_frame_lease_get_view(
                                          &s_display.last_successful_frame, &view);
    if (status != ESP_VISION_LIBS_OK) {
        return esp_vision_display_map_status(status);
    }
    *frame = view;
    return ESP_OK;
}

uint32_t esp_vision_display_get_width(void)
{
    return s_display.width;
}

uint32_t esp_vision_display_get_height(void)
{
    return s_display.height;
}

uint32_t esp_vision_display_get_backlight(void)
{
    return s_display.backlight;
}

esp_err_t esp_vision_display_set_backlight(uint32_t backlight)
{
    if (!esp_vision_display_is_ready()) {
        return ESP_ERR_INVALID_STATE;
    }

    s_display.backlight = esp_vision_display_clamp_backlight(backlight);
    esp_vision_board_display_set_backlight(s_display.backlight);
    return ESP_OK;
}

esp_err_t esp_vision_display_clear(bool display_off)
{
    if (!esp_vision_display_is_ready()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret = esp_vision_display_flush(ESP_VISION_DISPLAY_WAIT_FOREVER);
    if (ret != ESP_OK) {
        return ret;
    }

    if (display_off) {
        return esp_vision_display_panel_disp_on_off(false);
    }

    ret = esp_vision_display_panel_disp_on_off(true);
    if (ret != ESP_OK) {
        return ret;
    }
    esp_vision_display_ticket_t ticket = 0;
    ret = esp_vision_display_submit_pixels(NULL, s_display.framebuffer_size, &ticket);
    return (ret == ESP_OK) ? esp_vision_display_wait(ticket, ESP_VISION_DISPLAY_WAIT_FOREVER) : ret;
}

static esp_err_t esp_vision_display_workspace(size_t bytes)
{
    if (s_display.vision && s_display.vision_workspace >= bytes) {
        return ESP_OK;
    }
    if (s_display.vision) {
        esp_vision_libs_status_t status = esp_vision_libs_context_destroy(&s_display.vision);
        if (status != ESP_VISION_LIBS_OK) {
            return esp_vision_display_map_status(status);
        }
        s_display.vision_workspace = 0;
    }
    const size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    const size_t free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (bytes > free_psram) {
        return ESP_ERR_NO_MEM;
    }
    esp_vision_libs_context_config_t config = {
        .workspace_psram_bytes = bytes,
        .persistent_psram_limit = free_psram,
        .persistent_internal_limit = free_internal,
        .total_peak_psram_limit = free_psram,
        .total_peak_internal_limit = free_internal,
        .allow_psram_fallback_to_internal = true,
    };
    esp_vision_libs_status_t status = esp_vision_libs_context_create(&config, &s_display.vision);
    if (status == ESP_VISION_LIBS_OK) {
        s_display.vision_workspace = bytes;
    }
    return esp_vision_display_map_status(status);
}

static void esp_vision_display_get_fit_transform(const esp_vision_libs_rect_t *roi,
                                                 int *x,
                                                 int *y,
                                                 float *x_scale,
                                                 float *y_scale)
{
    float scale_x = (float)s_display.width / (float)roi->width;
    float scale_y = (float)s_display.height / (float)roi->height;
    float scale = (scale_x < scale_y) ? scale_x : scale_y;
    int out_w = (int)((float)roi->width * scale);
    int out_h = (int)((float)roi->height * scale);

    *x = ((int)s_display.width - out_w) / 2;
    *y = ((int)s_display.height - out_h) / 2;
    *x_scale = scale;
    *y_scale = scale;
}

static esp_err_t esp_vision_display_render(const esp_vision_image_source_t *input,
                                           const esp_vision_display_draw_config_t *config,
                                           esp_vision_libs_image_buffer_t destination)
{
    uint32_t width = esp_vision_image_source_width(input);
    uint32_t height = esp_vision_image_source_height(input);
    if (!width || !height || width > INT32_MAX || height > INT32_MAX) {
        return ESP_ERR_INVALID_SIZE;
    }
    esp_vision_libs_rect_t full_roi = {.width = (int32_t)width, .height = (int32_t)height};
    const esp_vision_libs_rect_t *roi = config && config->roi ? config->roi : &full_roi;
    int x = config ? config->x : 0;
    int y = config ? config->y : 0;
    float x_scale = config ? config->x_scale : 1.0f;
    float y_scale = config ? config->y_scale : 1.0f;
    if (roi->width <= 0 || roi->height <= 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!config || config->fit) {
        esp_vision_display_get_fit_transform(roi, &x, &y, &x_scale, &y_scale);
    }

    size_t source_bytes;
    if (input->compressed) {
        if (width > SIZE_MAX / sizeof(uint16_t) / height) {
            return ESP_ERR_INVALID_SIZE;
        }
        source_bytes = (size_t)width * height * sizeof(uint16_t);
    } else {
        source_bytes = input->raw.size_bytes;
    }
    size_t workspace_bytes;
    if (!input->compressed && input->raw.format == ESP_VISION_LIBS_RGB565_LE &&
            input->raw.stride_bytes == (size_t)width * sizeof(uint16_t) &&
            !((width | destination.width) & 1) &&
            !(((uintptr_t)input->raw.data | (uintptr_t)destination.data) & 3)) {
        // Libs borrows both packed RGB565 images for opaque scaling. Only
        // the destination row and the backend allocator's bookkeeping need space.
        workspace_bytes = destination.stride_bytes + 4096;
    } else {
        const size_t extra_workspace = 512 * 1024;
        if (destination.capacity_bytes > (SIZE_MAX - extra_workspace) / 2 ||
                source_bytes > (SIZE_MAX - extra_workspace - destination.capacity_bytes * 2) / 4) {
            return ESP_ERR_NO_MEM;
        }
        workspace_bytes = source_bytes * 4 + destination.capacity_bytes * 2 + extra_workspace;
    }
    esp_err_t ret = esp_vision_display_workspace(workspace_bytes);
    if (ret != ESP_OK) {
        return ret;
    }

    const esp_vision_libs_image_view_t *source = &input->raw;
    esp_vision_libs_image_view_t decoded;
    uint8_t *decoded_pixels = NULL;
    if (input->compressed) {
        decoded_pixels = esp_vision_memory_malloc(source_bytes, MALLOC_CAP_8BIT);
        if (!decoded_pixels) {
            return ESP_ERR_NO_MEM;
        }
        esp_vision_libs_image_buffer_t buffer = {
            .data = decoded_pixels,
            .capacity_bytes = source_bytes,
            .width = width,
            .height = height,
            .stride_bytes = (size_t)width * sizeof(uint16_t),
            .format = ESP_VISION_LIBS_RGB565_LE,
        };
        const esp_vision_libs_decode_config_t decode = {
            .codec = input->encoded.codec,
            .png_background_set = true,
            .png_background = {0, 0, 0},
        };
        esp_vision_libs_status_t status = esp_vision_libs_image_decode(s_display.vision, input->encoded.bytes, &decode, &buffer);
        if (status == ESP_VISION_LIBS_OK) {
            status = esp_vision_libs_image_buffer_as_view(&buffer, source_bytes, &decoded);
        }
        if (status != ESP_VISION_LIBS_OK) {
            free(decoded_pixels);
            return esp_vision_display_map_status(status);
        }
        source = &decoded;
    }

    memset(destination.data, 0, destination.capacity_bytes);
    esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = source};
    esp_vision_libs_transform_config_t transform = {
        .x_scale = fabsf(x_scale),
        .y_scale = fabsf(y_scale),
        .mirror_x = x_scale < 0,
        .mirror_y = y_scale < 0,
        .black_background = true,
        .rgb_channel = -1,
        .alpha = 255,
    };
    ret = esp_vision_display_map_status(esp_vision_libs_draw_image(s_display.vision, &destination, &operand,
    (esp_vision_libs_point_t) {
        x, y
    }, roi, &transform));
    free(decoded_pixels);
    return ret;
}

esp_err_t esp_vision_display_write_async(const esp_vision_image_source_t *input,
                                         const esp_vision_display_draw_config_t *config,
                                         esp_vision_display_ticket_t *ticket)
{
    if (!ticket || !input) {
        return ESP_ERR_INVALID_ARG;
    }
    *ticket = 0;
    if (!esp_vision_display_is_ready() || s_display.pending_ticket_valid) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_vision_display_media_frame_lease_t lease = {0};
    esp_vision_libs_status_t status = esp_vision_display_media_frame_pool_acquire(s_display.frame_pool, 0, &lease);
    if (status != ESP_VISION_LIBS_OK) {
        return esp_vision_display_map_status(status);
    }
    esp_vision_libs_image_buffer_t buffer = {0};
    status = esp_vision_display_media_frame_lease_get_buffer(&lease, &buffer);
    // Rendering consumes the borrowed Python input on the VM task. Only the
    // native RGB565 lease crosses the worker boundary.
    esp_err_t ret = status == ESP_VISION_LIBS_OK ? esp_vision_display_render(input, config, buffer) :
                    esp_vision_display_map_status(status);
    if (ret != ESP_OK) {
        (void)esp_vision_display_release_lease(&lease);
        return ret;
    }
    return esp_vision_display_submit_buffer(&lease, ticket);
}

esp_err_t esp_vision_display_write(const esp_vision_image_source_t *input, const esp_vision_display_draw_config_t *config)
{
    esp_err_t ret = esp_vision_display_flush(ESP_VISION_DISPLAY_WAIT_FOREVER);
    if (ret != ESP_OK) {
        return ret;
    }
    esp_vision_display_ticket_t ticket = 0;
    ret = esp_vision_display_write_async(input, config, &ticket);
    return (ret == ESP_OK) ? esp_vision_display_wait(ticket, ESP_VISION_DISPLAY_WAIT_FOREVER) : ret;
}
