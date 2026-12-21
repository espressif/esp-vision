# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
#
# SPDX-License-Identifier: Apache-2.0

MAIN_PY = """\
import sensor
import uvc

print("ESP-VISION EQUES_EQ5M ready")

try:
    sensor.reset()
    sensor.set_pixformat(sensor.RGB565)
    sensor.set_framesize(sensor.QVGA)
    sensor.skip_frames(time=1000)
    uvc.bind("preview")

    while True:
        img = sensor.snapshot()
        img.flush()
finally:
    uvc.reset()
    sensor.shutdown()
"""

README_TXT = """\
ESP-VISION EQUES_EQ5M

EQUES-EQ5M is the ESP32-P4X camera module for the ESP-Vision AI Camera at CES 2027.

Edit main.py to run your Python vision script.
Use the ESP-VISION extension for VS Code to run scripts and preview frames.
The default main.py captures 320x240 RGB565 frames from the SC2337P sensor for host preview and USB UVC streaming.
"""
