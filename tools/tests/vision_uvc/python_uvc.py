# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Run in RAM on a traced firmware while opening two consecutive UVC streams."""
import image
import time
import uvc


def wait_for(active):
    start = time.ticks_ms()
    while uvc.is_streaming() != active:
        if time.ticks_diff(time.ticks_ms(), start) > 12000:
            raise RuntimeError('stream transition timed out')
        time.sleep_ms(5)


def measure(preview):
    wait_for(True)
    mode = uvc.get_mode()
    w, h = mode['width'], mode['height']
    img = image.Image(w, h, image.RGB565)
    img.draw_rectangle((0, 0, w, h), color=(255, 255, 255), fill=True)
    for x in range(0, w, 8):
        img.draw_rectangle((x, 0, 4, h), color=(0, 0, 255), fill=True)
    jpeg = img.to_jpeg(quality=75, copy=True)
    if preview:
        uvc.bind('preview')
    start = time.ticks_ms()
    calls = accepted = elapsed = maximum = 0
    while uvc.is_streaming() and time.ticks_diff(time.ticks_ms(), start) < 2000:
        begin = time.ticks_us()
        if preview:
            jpeg.flush()
        else:
            accepted += int(uvc.write(jpeg))
        duration = time.ticks_diff(time.ticks_us(), begin)
        elapsed += duration
        maximum = max(maximum, duration)
        calls += 1
        time.sleep_ms(5)
    if not calls or (not preview and not accepted):
        raise RuntimeError('no publication')
    print('UVC_CALLS', int(preview), w, h, len(jpeg.bytearray()), calls, accepted, elapsed, maximum)
    wait_for(False)
    time.sleep_ms(150)
    uvc.reset()


uvc.reset()
try:
    measure(False)
    measure(True)
finally:
    uvc.reset()
print('UVC_PASS')
