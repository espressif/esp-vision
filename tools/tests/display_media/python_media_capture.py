# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Leave a deterministic async source-mutation frame visible for host capture.

Run as a continuous device script, capture debug.capture_screen after the
MEDIA_SCREEN_CAPTURE_READY marker, then stop the script. The finally block
releases the display on normal stop/soft reset.
"""

import display
import gc
import image
import json
import time

WIDTH = 160
HEIGHT = 120
SUBMITTED_COLOR = (248, 32, 16)
MUTATED_COLOR = (8, 8, 8)
INSET_COLOR = (248, 248, 248)


def checksum(frame):
    value = 2166136261
    for gy in range(7):
        y = (frame.height() - 1) * gy // 6
        for gx in range(9):
            x = (frame.width() - 1) * gx // 8
            pixel = frame.get_pixel(x, y)
            channels = pixel if isinstance(pixel, tuple) else (pixel,)
            for channel in channels:
                value = ((value ^ int(channel)) * 16777619) & 0xFFFFFFFF
    return value


lcd = display.Display()
try:
    lcd.clear()
    frame = image.Image(WIDTH, HEIGHT, image.RGB565)
    frame.draw_rectangle(0, 0, WIDTH, HEIGHT, color=SUBMITTED_COLOR, fill=True)
    frame.draw_rectangle(24, 20, 112, 80, color=INSET_COLOR, fill=True)
    submitted_checksum = checksum(frame)
    ticket = lcd.write_async(frame, fit=True)
    frame.draw_rectangle(0, 0, WIDTH, HEIGHT, color=MUTATED_COLOR, fill=True)
    mutated_checksum = checksum(frame)
    del frame
    gc.collect()
    lcd.wait(ticket)
    lcd.flush()
    info = lcd.media_info()
    assert not info["job_active"] and not info["job_quarantined"]
    print(
        "MEDIA_SCREEN_CAPTURE_READY",
        json.dumps(
            {
                "submitted_checksum": submitted_checksum,
                "mutated_checksum": mutated_checksum,
                "submitted_color": SUBMITTED_COLOR,
                "submitted_inset": INSET_COLOR,
                "mutated_color": MUTATED_COLOR,
                "media_info": info,
            }
        ),
    )
    while True:
        time.sleep_ms(1000)
finally:
    lcd.deinit()
