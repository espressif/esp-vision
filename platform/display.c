/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "display.h"

#include <math.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"

#include "boardconfig.h"
#include "ev_memory.h"

#ifdef ESP_VISION_USE_BOARD_MANAGER
#ifdef CONFIG_ESP_BOARD_DEV_LEDC_CTRL_SUPPORT
#include "driver/ledc.h"
#endif
#include "esp_board_manager.h"
#include "esp_board_manager_defs.h"
#include "esp_board_manager_includes.h"
#include "esp_log.h"
#endif

#include "esp_vision_libs/image/codec.h"
#include "esp_vision_libs/image/draw.h"
#include "esp_log.h"

#ifndef ESP_VISION_LCD_WIDTH
#define ESP_VISION_LCD_WIDTH (0)
#endif

#ifndef ESP_VISION_LCD_HEIGHT
#define ESP_VISION_LCD_HEIGHT (0)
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
    uint32_t width;
    uint32_t height;
    uint32_t backlight;
    esp_lcd_panel_io_handle_t io_handle;
    esp_lcd_panel_handle_t panel_handle;
    uint16_t *framebuffer;
    size_t framebuffer_size;
} esp_vision_display_context_t;

static esp_vision_display_context_t s_display;
static esp_vision_libs_context_t s_display_libs;
static size_t s_display_workspace;

static esp_err_t esp_vision_display_libs_error(esp_vision_libs_status_t status)
{
    switch (status) {
    case ESP_VISION_LIBS_OK: return ESP_OK;
    case ESP_VISION_LIBS_NO_MEMORY:
    case ESP_VISION_LIBS_BUFFER_TOO_SMALL: return ESP_ERR_NO_MEM;
    case ESP_VISION_LIBS_INVALID_ARGUMENT: return ESP_ERR_INVALID_ARG;
    case ESP_VISION_LIBS_UNSUPPORTED: return ESP_ERR_NOT_SUPPORTED;
    case ESP_VISION_LIBS_BUSY: return ESP_ERR_INVALID_STATE;
    default: return ESP_FAIL;
    }
}

static esp_err_t esp_vision_display_workspace(size_t bytes)
{
    if (s_display_libs && s_display_workspace >= bytes) {
        return ESP_OK;
    }
    if (s_display_libs) {
        esp_vision_libs_status_t status = esp_vision_libs_context_destroy(&s_display_libs);
        if (status != ESP_VISION_LIBS_OK) {
            return esp_vision_display_libs_error(status);
        }
        s_display_workspace = 0;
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
    esp_vision_libs_status_t status = esp_vision_libs_context_create(&config, &s_display_libs);
    if (status == ESP_VISION_LIBS_OK) {
        s_display_workspace = bytes;
    }
    return esp_vision_display_libs_error(status);
}

static uint32_t esp_vision_display_clamp_backlight(uint32_t backlight)
{
    return (backlight > 100U) ? 100U : backlight;
}

static void esp_vision_display_release_framebuffer(void)
{
    if (s_display.framebuffer != NULL) {
        heap_caps_free(s_display.framebuffer);
        s_display.framebuffer = NULL;
    }
    s_display.framebuffer_size = 0;
}

static esp_err_t esp_vision_display_alloc_framebuffer(uint32_t width, uint32_t height)
{
    size_t size = width * height * sizeof(uint16_t);

    s_display.framebuffer = esp_vision_memory_aligned_alloc(16,
                                                            size,
                                                            MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (s_display.framebuffer == NULL) {
        // The P4X_EYE SPI panel can stage a non-DMA draw source into bounded
        // DMA transfers. Keep this fallback explicit because it may not meet
        // the direct-DMA capability requirement above.
        s_display.framebuffer = esp_vision_memory_aligned_alloc_caps(16, size, MALLOC_CAP_8BIT);
    }
    if (s_display.framebuffer == NULL) {
        return ESP_ERR_NO_MEM;
    }

    s_display.framebuffer_size = size;
    memset(s_display.framebuffer, 0, s_display.framebuffer_size);
    return ESP_OK;
}

static esp_err_t esp_vision_display_panel_disp_on_off(bool on)
{
    esp_err_t ret = esp_lcd_panel_disp_on_off(s_display.panel_handle, on);
    return (ret == ESP_ERR_NOT_SUPPORTED) ? ESP_OK : ret;
}

static esp_err_t esp_vision_display_submit_frame(void)
{
    s_display.frame_valid = false;
    esp_err_t ret = esp_lcd_panel_draw_bitmap(s_display.panel_handle,
                                              0, 0, s_display.width, s_display.height,
                                              s_display.framebuffer);
#ifdef ESP_VISION_USE_BOARD_MANAGER
    bool drain_io = s_board_display_uses_spi;
#else
    bool drain_io = s_display.io_handle != NULL;
#endif
    if (drain_io && (s_display.io_handle != NULL)) {
        // Color transfers borrow the buffer asynchronously. A command-less
        // parameter transaction drains queued DMA before reuse or capture.
        esp_err_t drain_ret = esp_lcd_panel_io_tx_param(s_display.io_handle, -1, NULL, 0);
        if (ret == ESP_OK) {
            ret = drain_ret;
        }
    }
    s_display.frame_valid = (ret == ESP_OK);
    return ret;
}

void esp_vision_display_init0(void)
{
    esp_vision_display_deinit();
    memset(&s_display, 0, sizeof(s_display));
}

uint32_t esp_vision_display_get_default_width(void)
{
    return ESP_VISION_LCD_WIDTH;
}

uint32_t esp_vision_display_get_default_height(void)
{
    return ESP_VISION_LCD_HEIGHT;
}

esp_err_t esp_vision_display_init(uint32_t width, uint32_t height, uint32_t backlight)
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

    if (s_display.ready) {
        if ((s_display.width == width) && (s_display.height == height)) {
            return esp_vision_display_set_backlight(backlight);
        }
        esp_vision_display_deinit();
    }

    esp_err_t ret = esp_vision_display_alloc_framebuffer(width, height);
    if (ret != ESP_OK) {
        return ret;
    }

    ret = esp_vision_board_display_backlight_init();
    if (ret != ESP_OK) {
        esp_vision_display_release_framebuffer();
        return ret;
    }

    ret = esp_vision_board_display_init_panel(width, height, &s_display.io_handle, &s_display.panel_handle);
    if (ret != ESP_OK) {
        esp_vision_display_release_framebuffer();
        return ret;
    }

    s_display.ready = true;
    s_display.width = width;
    s_display.height = height;
    s_display.backlight = esp_vision_display_clamp_backlight(backlight);
    esp_vision_board_display_set_backlight(s_display.backlight);
    ret = esp_vision_display_clear(false);
    if (ret != ESP_OK) {
        esp_vision_display_deinit();
    }
    return ret;
}

void esp_vision_display_deinit(void)
{
    if (s_display_libs) {
        esp_vision_libs_status_t status = esp_vision_libs_context_destroy(&s_display_libs);
        if (status == ESP_VISION_LIBS_OK) {
            s_display_workspace = 0;
        } else {
            ESP_LOGE("display", "Libs context cleanup failed (%d)", (int)status);
        }
    }
    if ((s_display.panel_handle != NULL) || (s_display.io_handle != NULL)) {
        esp_vision_board_display_deinit_panel(s_display.io_handle, s_display.panel_handle);
        s_display.panel_handle = NULL;
        s_display.io_handle = NULL;
    }
    esp_vision_display_release_framebuffer();
    s_display.ready = false;
    s_display.width = 0;
    s_display.height = 0;
    s_display.backlight = 0;
}

bool esp_vision_display_is_ready(void)
{
    return s_display.ready;
}

esp_err_t esp_vision_display_get_frame(esp_vision_libs_image_view_t *frame)
{
    if (frame == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if ((ESP_VISION_LCD_WIDTH == 0) || (ESP_VISION_LCD_HEIGHT == 0)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (!s_display.ready || !s_display.frame_valid || (s_display.framebuffer == NULL)) {
        return ESP_ERR_INVALID_STATE;
    }
    *frame = (esp_vision_libs_image_view_t) {
        .data = (const uint8_t *)s_display.framebuffer,
        .size_bytes = s_display.framebuffer_size,
        .width = s_display.width,
        .height = s_display.height,
        .stride_bytes = (size_t)s_display.width * sizeof(uint16_t),
        .format = ESP_VISION_LIBS_RGB565_LE,
    };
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
    if (!s_display.ready) {
        return ESP_ERR_INVALID_STATE;
    }

    s_display.backlight = esp_vision_display_clamp_backlight(backlight);
    esp_vision_board_display_set_backlight(s_display.backlight);
    return ESP_OK;
}

esp_err_t esp_vision_display_clear(bool display_off)
{
    if (!s_display.ready) {
        return ESP_ERR_INVALID_STATE;
    }

    if (display_off) {
        return esp_vision_display_panel_disp_on_off(false);
    }

    esp_err_t ret = esp_vision_display_panel_disp_on_off(true);
    if (ret != ESP_OK) {
        return ret;
    }

    memset(s_display.framebuffer, 0, s_display.framebuffer_size);
    return esp_vision_display_submit_frame();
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

esp_err_t esp_vision_display_write(const esp_vision_image_source_t *input, const esp_vision_display_draw_config_t *config)
{
    if (!s_display.ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (input == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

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

    esp_vision_libs_image_buffer_t destination = {
        .data = (uint8_t *)s_display.framebuffer,
        .capacity_bytes = s_display.framebuffer_size,
        .width = s_display.width,
        .height = s_display.height,
        .stride_bytes = (size_t)s_display.width * sizeof(uint16_t),
                                         .format = ESP_VISION_LIBS_RGB565_LE,
    };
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
        esp_vision_libs_status_t status = esp_vision_libs_image_decode(s_display_libs, input->encoded.bytes, &decode, &buffer);
        if (status == ESP_VISION_LIBS_OK) {
            status = esp_vision_libs_image_buffer_as_view(&buffer, source_bytes, &decoded);
        }
        if (status != ESP_VISION_LIBS_OK) {
            free(decoded_pixels);
            return esp_vision_display_libs_error(status);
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
    ret = esp_vision_display_libs_error(esp_vision_libs_draw_image(s_display_libs, &destination, &operand,
    (esp_vision_libs_point_t) {
        x, y
    }, roi, &transform));
    free(decoded_pixels);
    return ret == ESP_OK ? esp_vision_display_submit_frame() : ret;
}
