# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Non-unit scaling with identical source and hints in both applications."""
import binascii
import gc
import image
import time


def geometry(bpp, case):
    w, h = 128, 64
    scale, hint = ((0.5, 0), (0.75, 0), (0.5, image.AREA), (0.75, image.BILINEAR), (1.25, 0))[case]
    data = bytearray((k * 73 + k // 31) & 255 for k in range(w * h * bpp))
    img = image.Image(w, h, image.GRAYSCALE if bpp == 1 else image.RGB565, buffer=data)
    for i in range(-1, 5):
        gc.collect()
        start = time.ticks_us()
        dst = img.copy(x_scale=scale, y_scale=scale, hint=hint)
        elapsed = time.ticks_diff(time.ticks_us(), start)
        assert dst.width() == int(w * scale) and dst.height() == int(h * scale)
        print('GEOM', bpp, case, i, elapsed, '%08x' % binascii.crc32(dst.bytearray()))
        del dst


for bpp in (1, 2):
    for case in range(5):
        geometry(bpp, case)
print('GEOM_PASS')
