/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "native_console.h"
#include "sdkconfig.h"
#ifdef CONFIG_NATIVE_USB_OTG_CONSOLE
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_console.h"
#include "tusb.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#endif

esp_err_t native_console_init(void)
{
#ifdef CONFIG_NATIVE_USB_OTG_CONSOLE
    const tinyusb_config_t usb = TINYUSB_DEFAULT_CONFIG();
    esp_err_t status = tinyusb_driver_install(&usb);
    if (status != ESP_OK) {
        return status;
    }
    tinyusb_config_cdcacm_t cdc = {0};
    status = tinyusb_cdcacm_init(&cdc);
    if (status != ESP_OK) {
        tinyusb_driver_uninstall();
        return status;
    }
    status = tinyusb_console_init(TINYUSB_CDC_ACM_0);
    if (status != ESP_OK) {
        tinyusb_cdcacm_deinit(TINYUSB_CDC_ACM_0);
        tinyusb_driver_uninstall();
        return status;
    }
    /* Keep CDC alive after the finite run so the terminal can read its result.
     * Waiting for DTR avoids dropping the beginning during USB re-enumeration.
     * A disconnected board still starts the finite workload after 60 seconds. */
    int64_t deadline = esp_timer_get_time() + 60000000;
    while (!tud_cdc_n_connected(0) && esp_timer_get_time() < deadline) {
        vTaskDelay(1);
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
#endif
    return ESP_OK;
}
