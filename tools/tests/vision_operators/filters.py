# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Run in RAM. Use the same in-place operation and fixtures as the native app."""
import binascii
import gc
import image
import time


def filters(bpp, case):
    w, h = 159, 120
    size = w * h * bpp
    data = bytearray((bytes(range(256)) * (1 + size // 256))[:size])
    if case == 5:
        data = bytearray(size)
    elif case == 8:
        data = bytearray((b'\xff' * 80 + b'\0' * 79) * h)
    elif case == 9:
        for k in range(size):
            data[k] = (k * 73 + (k >> 3) * 11) & 255
    threshold = (0, 0) if case == 6 else (255, 255) if case == 7 else (100, 200)
    for i in range(-1, 5):
        img = image.Image(w, h, image.GRAYSCALE if bpp == 1 else image.RGB565, buffer=bytearray(data))
        gc.collect()
        before = gc.mem_free()
        start = time.ticks_us()
        if case == 0:
            img.mean(1)
        elif case == 1:
            img.morph(1, (-1, 0, 1, -2, 0, 2, -1, 0, 1), mul=1)
        elif case == 2:
            img.gaussian(1, mul=0.0625)
        elif case == 3:
            img.erode(1, threshold=8)
        else:
            img.find_edges(image.EDGE_CANNY, threshold=threshold)
        elapsed = time.ticks_diff(time.ticks_us(), start)
        used = before - gc.mem_free()
        print('FILTER', bpp, case, i, elapsed, '%08x' % binascii.crc32(img.bytearray()), used)


for bpp in (1, 2):
    for case in range(10 if bpp == 1 else 4):
        filters(bpp, case)
print('FILTER_PASS')
