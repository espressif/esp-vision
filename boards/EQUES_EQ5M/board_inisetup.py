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

Edit main.py to run your Python vision script.
Use the ESP-VISION VSCode extension to run scripts and preview frames.
The default main.py streams SC2337P camera frames to the host preview and the UVC camera.
"""
