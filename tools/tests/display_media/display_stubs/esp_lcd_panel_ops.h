/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef MEDIA_TEST_DISPLAY_LCD_OPS_H
#define MEDIA_TEST_DISPLAY_LCD_OPS_H
#include <stdbool.h>
#include "esp_err.h"
typedef void *esp_lcd_panel_handle_t;
esp_err_t esp_lcd_panel_disp_on_off(esp_lcd_panel_handle_t handle, bool on);
esp_err_t esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t handle,
                                    int x_start, int y_start,
                                    int x_end, int y_end,
                                    const void *color_data);
#endif
