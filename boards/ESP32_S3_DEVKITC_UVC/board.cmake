# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
#
# SPDX-License-Identifier: Apache-2.0

set(ESP_VISION_USE_BOARD_MANAGER OFF)

list(APPEND IDF_COMPONENTS
    esp_driver_spi
    espressif__usb_host_uvc
    espressif__esp_new_jpeg
)
