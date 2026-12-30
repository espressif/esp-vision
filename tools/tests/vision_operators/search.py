# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Step and tie handling, including the non-exhaustive path."""
import binascii
import gc
import image
import time


def search(w, case):
    data = bytearray(64 * 32)
    pattern = bytearray((k * 73 + k // 7) & 255 for k in range(w * 8))
    for x in ((4, 36) if case == 2 else (24,)):
        for y in range(8):
            start = (y + 12) * 64 + x
            data[start:start + w] = pattern[y * w:(y + 1) * w]
    src = image.Image(64, 32, image.GRAYSCALE, buffer=data)
    needle = image.Image(w, 8, image.GRAYSCALE, buffer=pattern)
    mode = image.SEARCH_DS if case == 3 else image.SEARCH_EX
    step = 2 if case == 1 else 1
    for i in range(-1, 5):
        gc.collect()
        start = time.ticks_us()
        result = src.find_template(needle, -1.0, step=step, search=mode)
        elapsed = time.ticks_diff(time.ticks_us(), start)
        if case != 3:
            assert result == (4 if case == 2 else 24, 12, w, 8), result
        assert result and result[2:] == (w, 8)
        print('SEARCH', w, case, i, elapsed, '%08x' % binascii.crc32(bytes(result)))


for width in (15, 16, 17):
    for case in range(4):
        search(width, case)
print('SEARCH_PASS')
