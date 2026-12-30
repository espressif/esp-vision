# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Standalone S3 MicroPython probe for bitmap fallback and RGB565 allocation tails."""
import binascii
import gc
import image
import time


def measure(name, prepare, call, check, batches=10, count=12, modes=(True, False)):
    # Preserve the caller's GC policy even if a conversion or assertion fails.
    enabled = gc.isenabled()
    try:
        for auto in modes:
            samples = [0] * (batches * count)
            for batch in range(batches):
                gc.collect()
                if auto:
                    gc.enable()
                else:
                    gc.disable()
                for i in range(count):
                    source = prepare()
                    start = time.ticks_us()
                    result = call(source)
                    elapsed = time.ticks_diff(time.ticks_us(), start)
                    samples[batch * count + i] = elapsed
                    check(result)
                    del result
            samples.sort()
            n = len(samples)
            print('S3ALLOC', name, int(auto), n, samples[(n - 1) // 2], samples[(95 * n - 1) // 100], samples[-1])
    finally:
        if enabled:
            gc.enable()
        else:
            gc.disable()


def bitmap():
    original = bytes((53, 90, 127, 164, 201, 238, 19))
    data = bytearray(original)
    ranges = [(32, 166)]

    def prepare():
        data[:] = original
        return image.Image(7, 1, image.GRAYSCALE, buffer=data)

    def check(result):
        assert result.format() == image.BINARY
        assert result.bytearray()[0] & 127 == 15

    for copy in (False, True):
        def pack(src):
            return src.binary(ranges, to_bitmap=True, copy=copy, invert=False)

        measure('pack.copy' if copy else 'pack.inplace', prepare, pack, check)
        if copy:
            assert data == original
        else:
            assert data[0] == 15 and data[1:] == original[1:]


def rgb565():
    w, h = 160, 48
    block = bytes((i * 37 + 53) & 255 for i in range(256))
    data = bytearray(block * (w * h // 256))
    src = image.Image(w, h, image.GRAYSCALE, buffer=data)
    dst = image.Image(w, h, image.RGB565)
    expected = bytearray()
    for v in block:
        pixel = (v >> 3) << 11 | (v >> 2) << 5 | (v >> 3)
        expected.extend(bytes((pixel & 255, pixel >> 8)))
    crc = binascii.crc32(bytes(expected) * (w * h // 256))

    def check(result):
        assert result.format() == image.RGB565 and result.width() == w and result.height() == h
        assert binascii.crc32(result.bytearray()) == crc

    measure('rgb.out', lambda: src, lambda im: im.to_rgb565(out=dst), check)
    measure('rgb.copy', lambda: src, lambda im: im.to_rgb565(copy=True), check)
    # Automatic collection must remain enabled for a stream larger than PSRAM.
    measure('rgb.continuous', lambda: src, lambda im: im.to_rgb565(copy=True), check,
            batches=1, count=600, modes=(True,))
    # A copy must survive collection and subsequent writes to both source and destination.
    retained = src.to_rgb565(copy=True)
    assert data == block * (w * h // 256)
    data[0] = 0
    assert src.to_rgb565(out=dst) is dst
    other = src.to_rgb565(copy=True)
    gc.collect()
    assert binascii.crc32(other.bytearray()) != crc
    check(retained)


bitmap()
rgb565()
print('S3ALLOC_PASS')
