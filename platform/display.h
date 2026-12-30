/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "image_source.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int x;
    int y;
    float x_scale;
    float y_scale;
    bool fit;
    const esp_vision_libs_rect_t *roi;
} esp_vision_display_draw_config_t;

typedef uint64_t esp_vision_display_ticket_t;

typedef struct {
    int32_t configured_core;
    int32_t worker_core;
    uint32_t task_stack_bytes;
    uint32_t stack_high_water_bytes;
    uint32_t task_priority;
    uint32_t frame_count;
    size_t frame_storage_bytes;
    uint32_t active_leases;
    bool job_active;
    bool job_quarantined;
} esp_vision_display_media_info_t;

#define ESP_VISION_DISPLAY_WAIT_FOREVER UINT32_MAX

void esp_vision_display_init0(void);
uint32_t esp_vision_display_get_default_width(void);
uint32_t esp_vision_display_get_default_height(void);
esp_err_t esp_vision_display_init(uint32_t width, uint32_t height, uint32_t backlight,
                                  int32_t worker_core);
esp_err_t esp_vision_display_deinit(void);
// A finalizer gets one nonblocking cleanup attempt. BUSY preserves the native
// executor, pool, leases, and panel handles for explicit cleanup or soft reset.
esp_err_t esp_vision_display_try_deinit(void);
bool esp_vision_display_has_native_resources(void);
bool esp_vision_display_is_ready(void);
uint32_t esp_vision_display_get_width(void);
uint32_t esp_vision_display_get_height(void);
uint32_t esp_vision_display_get_backlight(void);
esp_err_t esp_vision_display_set_backlight(uint32_t backlight);
esp_err_t esp_vision_display_clear(bool display_off);
esp_err_t esp_vision_display_write(const esp_vision_image_source_t *input, const esp_vision_display_draw_config_t *config);
esp_err_t esp_vision_display_write_async(const esp_vision_image_source_t *input,
                                         const esp_vision_display_draw_config_t *config,
                                         esp_vision_display_ticket_t *ticket);
esp_err_t esp_vision_display_wait(esp_vision_display_ticket_t ticket, uint32_t timeout_ms);
esp_err_t esp_vision_display_flush(uint32_t timeout_ms);
esp_err_t esp_vision_display_set_worker_core(int32_t core_id);
esp_err_t esp_vision_display_get_media_info(esp_vision_display_media_info_t *info);
// Borrow the last successful RGB565 frame on the VM task. Wait for an active
// transfer without consuming its ticket or result. The view expires on the
// next accepted write, clear, or deinit.
// No panel readback is performed.
esp_err_t esp_vision_display_get_frame(esp_vision_libs_image_view_t *frame);

#ifdef __cplusplus
}
#endif
