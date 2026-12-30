# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Retest shifted RGB, binary tails and odd YVYU with controlled allocation."""
import binascii
import gc
import image
import time
import uctypes


def trial(arena, kind, collect, n):
    w, h = (321, 48) if kind >= 5 else (160, 48) if kind < 2 else (7, 1)
    size = w * h * (2 if kind >= 5 else 1)
    start = ((-uctypes.addressof(arena)) & 32767) + 16 + (2 if kind in (0, 4) else 0)
    raw = memoryview(arena)[start:start + size]
    lo = memoryview(arena)[start - 16:start]
    hi = memoryview(arena)[start + size:start + size + 16]
    lo[:] = hi[:] = b'\xa5' * 16
    data = bytes((k * 37 + 53) & 255 for k in range(size))
    raw[:] = data
    fmt = (image.YUV422 | 256) if kind >= 5 else image.GRAYSCALE
    out = None
    if kind in (0, 6):
        offset = start - 2 if kind == 0 else start
        pos = offset + 32768
        end = pos + w * h * (2 if kind == 0 else 1)
        buf = memoryview(arena)[pos:end]
        before, after = memoryview(arena)[pos - 16:pos], memoryview(arena)[end:end + 16]
        before[:] = after[:] = b'\xa5' * 16
        out = image.Image(w, h, image.RGB565 if kind == 0 else image.GRAYSCALE, buffer=buf)
    limits = [(32, 166)]
    times = [0] * n
    ref = None
    gc.collect()
    for i in range(-1, n):
        raw[:] = data
        src = image.Image(w, h, fmt, buffer=raw)
        if collect:
            gc.collect()
        t = time.ticks_us()
        if kind == 0:
            result = src.to_rgb565(out=out)
        elif kind == 5:
            result = src.to_grayscale(copy=True)
        elif kind == 6:
            result = src.to_grayscale(out=out)
        else:
            result = src.binary(limits, to_bitmap=True, copy=kind != 2)
        dt = time.ticks_diff(time.ticks_us(), t)
        if i >= 0:
            times[i] = dt
        assert lo == hi == b'\xa5' * 16 and (kind == 2 or raw == data)
        if out is not None:
            assert result is out and before == after == b'\xa5' * 16
        value = result.bytearray()
        if w == 7:
            value = bytes((value[0] & 127,))
        if ref is None:
            ref = bytes(value)
            if kind == 0:
                for k, v in enumerate(data):
                    assert ref[2 * k] | (ref[2 * k + 1] << 8) == (v >> 3) | ((v >> 2) << 5) | ((v >> 3) << 11)
            if kind == 1:
                for k, v in enumerate(data):
                    assert (ref[k >> 3] >> (k & 7)) & 1 == (32 <= v <= 166)
            if kind >= 5:
                assert ref == bytes(data[k] for k in range(0, size, 2))
            if w == 7:
                assert ref[0] == sum(1 << j for j in range(7) if 32 <= data[j] <= 166)
        assert value == ref
        del src, result, value
    times.sort()
    print('TAIL', kind, collect, n, uctypes.addressof(raw), '%08x' % binascii.crc32(ref),
          sum(times) / n, (times[(n - 1) // 2] + times[n // 2]) / 2, times[(95 * n - 1) // 100], max(times))


def check_bitmap_ranges():
    # Verify the common pair and the generic parser against individual pixels.
    cases = (([(32, 166)], 32, 166), (((32, 166),), 32, 166),
             ([[166, 32]], 32, 166), ([(-9, 999)], 0, 255),
             ([(0, 0)], 0, 0), ([(255, 255)], 255, 255),
             ([(100,)], 100, 255), ([(3, 100, 0, 0)], 3, 100))
    for w in (7, 31, 32, 33, 160, 319, 321):
        data = bytes((i * 37 + 53) & 255 for i in range(w * 3))
        stride = ((w + 31) // 32) * 4
        for limits, low, high in cases:
            for invert in (False, True):
                for copy in (False, True):
                    raw = bytearray(data)
                    src = image.Image(w, 3, image.GRAYSCALE, buffer=raw)
                    out = src.binary(limits, invert=invert, to_bitmap=True, copy=copy)
                    assert out.format() == image.BINARY
                    assert src.format() == (image.GRAYSCALE if copy else image.BINARY)
                    if copy:
                        assert raw == data
                    bits = out.bytearray()
                    for y in range(3):
                        for x in range(w):
                            bit = (bits[y * stride + (x >> 3)] >> (x & 7)) & 1
                            assert bit == ((low <= data[y * w + x] <= high) ^ invert)


def tails(n):
    arena = bytearray(32768 * 3)
    for kind in range(7):
        for collect in range(2):
            trial(arena, kind, collect, n)


tails(globals().get('SAMPLES', 30))
check_bitmap_ranges()
print('TAIL_PASS')
