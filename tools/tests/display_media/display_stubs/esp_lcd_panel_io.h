/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef MEDIA_TEST_DISPLAY_LCD_IO_H
#define MEDIA_TEST_DISPLAY_LCD_IO_H
#include <stddef.h>
#include "esp_err.h"
typedef void *esp_lcd_panel_io_handle_t;
esp_err_t esp_lcd_panel_io_tx_param(esp_lcd_panel_io_handle_t handle,
                                    int command, const void *data, size_t size);
#endif
