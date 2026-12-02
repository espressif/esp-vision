# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
#
# SPDX-License-Identifier: Apache-2.0

MAIN_PY = """\
import display
import sensor
import time

print("ESP-VISION ESP32_S3_DEVKITC_UVC ready")

lcd = display.Display()

try:
    sensor.reset()
    sensor.set_pixformat(sensor.RGB565)
    sensor.set_framesize(sensor.QVGA)
    sensor.skip_frames(time=500)

    while True:
        img = sensor.snapshot()
        lcd.write(img)
        time.sleep_ms(10)
finally:
    sensor.shutdown()
    lcd.deinit()
"""

README_TXT = """\
ESP-VISION ESP32_S3_DEVKITC_UVC

Hardware:
- ESP32-S3-DevKitC-1 (N16R8), connect PC to the UART Type-C port
- USB UVC Camera on GPIO19 (D-) / GPIO20 (D+)
- 2.0-inch ST7789 240x320 SPI LCD on GPIO4/5/6/7/15/16

Edit main.py to run your Python vision script.
"""
