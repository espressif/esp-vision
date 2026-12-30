# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Compare thin lines, circles and masked clears, including call allocation."""
import binascii
import gc
import image
import time


def draw(bpp, case):
    w, h = 127, 55
    data = bytearray(w * h)
    for k in range(len(data)):
        data[k] = (127 if case == 5 else 128 if case == 6 else (k & 1) * 255 if case == 7
                   else ((k // 48) & 1) * 255 if case == 8 else (k * 73 + k // 7) & 255)
    mask = image.Image(w, h, image.GRAYSCALE, buffer=data)
    for i in range(-1, 5):
        buf = bytearray(b'\xff' * (w * h * bpp))
        img = image.Image(w, h, image.GRAYSCALE if bpp == 1 else image.RGB565, buffer=buf)
        gc.collect()
        before = gc.mem_free()
        start = time.ticks_us()
        if case < 3:
            img.draw_line(125, 30, 125 if case == 1 else 0, 30 if case == 0 else 1, color=0)
        elif case < 5:
            img.draw_circle(60, 26, 23, color=0, fill=case == 4)
        else:
            img.clear(mask=mask)
        elapsed = time.ticks_diff(time.ticks_us(), start)
        used = before - gc.mem_free()
        print('DRAW', bpp, case, i, elapsed, '%08x' % binascii.crc32(img.bytearray()), used)


for bpp in (1, 2):
    for case in range(10):
        draw(bpp, case)
print('DRAW_PASS')
