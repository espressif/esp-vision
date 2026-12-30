# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""BGGR and explicit LUTs, including odd widths and a reused destination."""
import binascii
import gc
import image
import time


def colors(w, case):
    h = 24
    data = bytearray((k * 73 + k // 31) & 255 for k in range(w * h))
    src = image.Image(w, h, image.BAYER if case < 2 else image.GRAYSCALE, buffer=data)
    roi = (1, 1, w - 2, h - 2) if case == 1 else (0, 0, w, h)
    table = bytearray((k * 11 + case) & 255 for k in range(512))
    palette = image.Image(256, 1, image.RGB565, buffer=table)
    dest = image.Image(roi[2], roi[3], image.RGB565)
    if case == 0:
        try:
            src.to_rgb565(out=dest)
        except ValueError as exc:
            assert 'out requires' in str(exc)
        else:
            raise AssertionError('edge Bayer out accepted')
    for i in range(-1, 5):
        gc.collect()
        start = time.ticks_us()
        if case == 0:
            dst = src.to_rgb565(copy=True)
        elif case == 1:
            dst = src.to_rgb565(roi=roi, out=dest)
        elif case == 2:
            dst = src.to_rainbow(color_palette=palette, out=dest)
        else:
            dst = src.to_ironbow(color_palette=palette, out=dest)
        elapsed = time.ticks_diff(time.ticks_us(), start)
        assert (dst is dest) == (case != 0)
        print('COLOR', w, case, i, elapsed, '%08x' % binascii.crc32(dst.bytearray()))
        del dst


for width in (319, 320):
    for case in range(4):
        colors(width, case)
print('COLOR_PASS')
