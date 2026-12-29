# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Use the same grayscale fixtures as the standalone statistics smoke test."""
import binascii
import gc
import image
import time


def measure(pattern, bins):
    w, h = 319, 240
    tile = (b'\x00', b'\xff', b'\x00\xff', bytes(range(256)))[pattern]
    buf = bytearray((tile * (w * h // len(tile) + 1))[:w * h])
    src = image.Image(w, h, image.GRAYSCALE, buffer=buf)
    try:
        src.get_histogram(roi=(0, 0, 0, h), bins=bins)
    except OSError as exc:
        assert "ROI" in str(exc)
    else:
        raise AssertionError('empty ROI accepted')
    for i in range(-1, 5):
        target = src.copy()
        gc.collect()
        a = time.ticks_us()
        hist = src.get_histogram(bins=bins)
        b = time.ticks_us()
        reduced = hist.get_statistics()
        c = time.ticks_us()
        stats = src.get_statistics(bins=bins)
        d = time.ticks_us()
        line = src.get_regression([(192, 255)], x_stride=2, y_stride=1)
        e = time.ticks_us()
        target.histeq()
        f = time.ticks_us()
        assert stats[0:8] == reduced[0:8]
        assert abs(sum(hist.bins()) - 1) < 0.0001
        diff = time.ticks_diff
        print('STAT', pattern, bins, i, diff(b, a), '-', diff(c, b), diff(d, c), diff(e, d), diff(f, e), '-',
              '%08x' % binascii.crc32(src.bytearray()), '%08x' % binascii.crc32(target.bytearray()),
              stats.mean(), int(line is not None))


for pattern in range(4):
    for bins in (256, 17):
        measure(pattern, bins)
print('STAT_PASS')
