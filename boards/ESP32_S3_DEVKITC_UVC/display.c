/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_lcd_panel_interface.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"

#include "boardconfig.h"

static const char *TAG = "esp_vision_lcd";

#define ESP_VISION_LCD_BOUNCE_PIXELS ((size_t)ESP_VISION_LCD_WIDTH * (size_t)ESP_VISION_LCD_DMA_CHUNK_LINES)

static bool s_backlight_ready;
static bool s_spi_bus_ready;
static esp_lcd_panel_io_handle_t s_io_handle;
static DMA_ATTR uint16_t s_dma_bounce_buf[ESP_VISION_LCD_BOUNCE_PIXELS];
static const size_t s_dma_bounce_pixels = ESP_VISION_LCD_BOUNCE_PIXELS;

static esp_err_t (*s_st7789_draw_bitmap)(esp_lcd_panel_t *panel,
                                         int x_start,
                                         int y_start,
                                         int x_end,
                                         int y_end,
                                         const void *color_data);

/*
 * Stage PSRAM RGB565 frames through a small internal DMA bounce buffer in strips,
 * performing the big-endian byte swap out-of-place so:
 *   1) SPI DMA never fails with ESP_ERR_NO_MEM on full-frame PSRAM buffers;
 *   2) platform/display.c's framebuffer stays intact in native RGB565 for CLI screen capture.
 */
static esp_err_t esp_vision_st7789_draw_bitmap_chunked(esp_lcd_panel_t *panel,
                                                       int x_start,
                                                       int y_start,
                                                       int x_end,
                                                       int y_end,
                                                       const void *color_data)
{
    if ((panel == NULL) || (color_data == NULL) || (s_st7789_draw_bitmap == NULL)) {
        return ESP_ERR_INVALID_STATE;
    }

    int width = x_end - x_start;
    int height = y_end - y_start;
    if ((width <= 0) || (height <= 0)) {
        return ESP_OK;
    }

    if (s_dma_bounce_pixels < (size_t)width) {
        return ESP_ERR_NO_MEM;
    }

    int max_rows_per_chunk = (int)(s_dma_bounce_pixels / (size_t)width);
    if (max_rows_per_chunk < 1) {
        max_rows_per_chunk = 1;
    }

    const uint16_t *src = (const uint16_t *)color_data;
    for (int row = 0; row < height; row += max_rows_per_chunk) {
        int chunk_rows = height - row;
        if (chunk_rows > max_rows_per_chunk) {
            chunk_rows = max_rows_per_chunk;
        }

        size_t chunk_pixels = (size_t)width * (size_t)chunk_rows;
        const uint16_t *chunk_src = src + ((size_t)row * (size_t)width);
        for (size_t i = 0; i < chunk_pixels; i++) {
            uint16_t p = chunk_src[i];
            s_dma_bounce_buf[i] = (uint16_t)((p >> 8) | (p << 8));
        }

        esp_err_t ret = s_st7789_draw_bitmap(panel,
                                             x_start,
                                             y_start + row,
                                             x_end,
                                             y_start + row + chunk_rows,
                                             s_dma_bounce_buf);
        if (ret != ESP_OK) {
            return ret;
        }

        if (s_io_handle != NULL) {
            ret = esp_lcd_panel_io_tx_param(s_io_handle, -1, NULL, 0);
            if (ret != ESP_OK) {
                return ret;
            }
        }
    }

    return ESP_OK;
}

esp_err_t esp_vision_board_display_backlight_init(void)
{
#if ESP_VISION_LCD_PIN_BL >= 0
    if (s_backlight_ready) {
        return ESP_OK;
    }

    const ledc_timer_config_t timer_cfg = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = ESP_VISION_LCD_BACKLIGHT_TIMER,
        .freq_hz = ESP_VISION_LCD_BACKLIGHT_PWM_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    esp_err_t ret = ledc_timer_config(&timer_cfg);
    if (ret != ESP_OK) {
        return ret;
    }

    const ledc_channel_config_t channel_cfg = {
        .gpio_num = ESP_VISION_LCD_PIN_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = ESP_VISION_LCD_BACKLIGHT_CH,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = ESP_VISION_LCD_BACKLIGHT_TIMER,
        .duty = 0,
        .hpoint = 0,
        .flags = {
            .output_invert = ESP_VISION_LCD_BACKLIGHT_OUTPUT_INVERT,
        },
    };
    ret = ledc_channel_config(&channel_cfg);
    if (ret != ESP_OK) {
        return ret;
    }

    s_backlight_ready = true;
#endif
    return ESP_OK;
}

void esp_vision_board_display_set_backlight(uint32_t backlight)
{
#if ESP_VISION_LCD_PIN_BL >= 0
    if (!s_backlight_ready) {
        return;
    }
    if (backlight > 100U) {
        backlight = 100U;
    }
    const uint32_t max_duty = (1U << LEDC_TIMER_10_BIT) - 1U;
    uint32_t duty = (backlight * max_duty) / 100U;
    if ((ledc_set_duty(LEDC_LOW_SPEED_MODE, ESP_VISION_LCD_BACKLIGHT_CH, duty) != ESP_OK) ||
            (ledc_update_duty(LEDC_LOW_SPEED_MODE, ESP_VISION_LCD_BACKLIGHT_CH) != ESP_OK)) {
        ESP_LOGW(TAG, "failed to update LCD backlight duty");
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
    if ((width != ESP_VISION_LCD_WIDTH) || (height != ESP_VISION_LCD_HEIGHT)) {
        return ESP_ERR_INVALID_ARG;
    }

    *io_handle = NULL;
    *panel_handle = NULL;

    if (s_spi_bus_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_lcd_panel_handle_t panel = NULL;
    size_t bounce_bytes = sizeof(s_dma_bounce_buf);

    const spi_bus_config_t buscfg = {
        .sclk_io_num = ESP_VISION_LCD_PIN_CLK,
        .mosi_io_num = ESP_VISION_LCD_PIN_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = (int)bounce_bytes,
    };

    esp_err_t ret = spi_bus_initialize(ESP_VISION_LCD_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK) {
        goto fail;
    }
    s_spi_bus_ready = true;

    const esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = ESP_VISION_LCD_PIN_DC,
        .cs_gpio_num = ESP_VISION_LCD_PIN_CS,
        .pclk_hz = ESP_VISION_LCD_PIXEL_CLOCK_HZ,
        .lcd_cmd_bits = ESP_VISION_LCD_CMD_BITS,
        .lcd_param_bits = ESP_VISION_LCD_PARAM_BITS,
        .spi_mode = ESP_VISION_LCD_SPI_MODE,
        .trans_queue_depth = ESP_VISION_LCD_TRANS_QUEUE_DEPTH,
    };

    esp_lcd_panel_io_handle_t io = NULL;
    ret = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)ESP_VISION_LCD_SPI_HOST, &io_config, &io);
    if (ret != ESP_OK) {
        goto fail;
    }
    s_io_handle = io;

    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = ESP_VISION_LCD_PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = ESP_VISION_LCD_BPP,
    };

    ret = esp_lcd_new_panel_st7789(io, &panel_config, &panel);
    if (ret != ESP_OK) {
        goto fail;
    }

    ret = esp_lcd_panel_reset(panel);
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = esp_lcd_panel_init(panel);
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = esp_lcd_panel_invert_color(panel, ESP_VISION_LCD_INVERT_COLOR != 0);
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = esp_lcd_panel_swap_xy(panel, ESP_VISION_LCD_SWAP_XY != 0);
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = esp_lcd_panel_mirror(panel, ESP_VISION_LCD_MIRROR_X != 0, ESP_VISION_LCD_MIRROR_Y != 0);
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = esp_lcd_panel_disp_on_off(panel, true);
    if (ret != ESP_OK) {
        goto fail;
    }

    s_st7789_draw_bitmap = panel->draw_bitmap;
    panel->draw_bitmap = esp_vision_st7789_draw_bitmap_chunked;
    *io_handle = io;
    *panel_handle = panel;
    return ESP_OK;

fail:
    if (panel != NULL) {
        (void)esp_lcd_panel_del(panel);
    }
    if (s_io_handle != NULL) {
        (void)esp_lcd_panel_io_del(s_io_handle);
        s_io_handle = NULL;
    }
    if (s_spi_bus_ready) {
        (void)spi_bus_free(ESP_VISION_LCD_SPI_HOST);
        s_spi_bus_ready = false;
    }
    return ret;
}

void esp_vision_board_display_deinit_panel(esp_lcd_panel_io_handle_t io_handle,
                                           esp_lcd_panel_handle_t panel_handle)
{
    esp_vision_board_display_set_backlight(0);

    if (panel_handle != NULL) {
        (void)esp_lcd_panel_disp_on_off(panel_handle, false);
        (void)esp_lcd_panel_del(panel_handle);
    }
    if (io_handle != NULL) {
        (void)esp_lcd_panel_io_del(io_handle);
    }
    s_io_handle = NULL;
    s_st7789_draw_bitmap = NULL;

    if (s_spi_bus_ready) {
        (void)spi_bus_free(ESP_VISION_LCD_SPI_HOST);
        s_spi_bus_ready = false;
    }
}
