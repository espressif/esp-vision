# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Append run_decode() on P4 or S31 firmware. A diagnostic build also checks dispatch."""

import binascii
import esp32
import gc
import hashlib
import image
import math
import time


def _digest(data):
    return binascii.hexlify(hashlib.sha256(data).digest()).decode()


def _quality(src, dst, gray, step=37):
    # Sample all color bars and multiple rows. Compare against pre-encode pixels.
    error = count = 0
    for i in range(0, len(src), step if gray else step * 2):
        if gray:
            error += (src[i] - dst[i]) ** 2
            count += 1
        else:
            a = src[i] | (src[i + 1] << 8)
            b = dst[i] | (dst[i + 1] << 8)
            for shift, mask, scale in ((11, 31, 8), (5, 63, 4), (0, 31, 8)):
                error += ((((a >> shift) & mask) - ((b >> shift) & mask)) * scale) ** 2
                count += 1
    return 10 * math.log10(65025 * count / error) if error else float("inf")


def _fixture(w, h, gray, sampling):
    fmt = image.GRAYSCALE if gray else image.RGB565
    if gray:
        row = bytes(x * 255 // w for x in range(w))
    else:
        colors = (0xf800, 0x07e0, 0x001f, 0xffff, 0x0000)
        row = b''.join(bytes((c & 255, c >> 8)) * (w // len(colors)) for c in colors)
    src = image.Image(w, h, fmt, buffer=bytearray(row * h))
    encoded = src.to_jpeg(copy=True, quality=75, subsampling=sampling)
    out = image.Image(w, h, fmt)
    convert = encoded.to_grayscale if gray else encoded.to_rgb565
    return src, encoded, out, convert


def run_range():
    # Neutral steps carried by a color JPEG exercise the RGB conversion.
    ab = getattr(image, '_ab', None)
    row = b''
    for i in range(32):
        c = (i << 11) | (((i * 63 + 15) // 31) << 5) | i
        row += bytes((c & 255, c >> 8)) * 16
    src = image.Image(512, 64, image.RGB565, buffer=bytearray(row * 64))
    out = image.Image(512, 64, image.RGB565)
    if ab:
        ab(1)
    jpg = src.to_jpeg(copy=True, quality=90, subsampling=image.JPEG_SUBSAMPLING_420)
    for arm in ((0, 4, 1) if ab else (1,)):
        if ab:
            ab(arm)
        assert jpg.to_rgb565(out=out) is out
        if ab:
            assert ab(2) == (16 if arm else 0) and ab() == int(bool(arm))
        pixels = out.bytearray()
        green = [((pixels[x] | (pixels[x + 1] << 8)) >> 5) & 63 for x in range(16, len(row), 32)]
        print('RAMP', arm if ab else 'default', len(set(green)), green)
        if arm == 1:
            assert all(green[i] < green[i + 1] for i in range(31))


def run_decode(loops=1000, samples=30):
    run_range()
    ab = getattr(image, '_ab', None)
    modes = (('gray', image.JPEG_SUBSAMPLING_AUTO), ('420', image.JPEG_SUBSAMPLING_420),
             ('422', image.JPEG_SUBSAMPLING_422), ('444', image.JPEG_SUBSAMPLING_444))
    cases = []
    for name, sampling in modes:
        gray = name == 'gray'
        src, encoded, out, convert = _fixture(320, 240, gray, sampling)
        source_hash = _digest(encoded.bytearray())
        for arm in ((0, 1) if ab else (1,)):
            gc.collect()
            timings = []
            hits = 0
            for i in range(-3, samples):
                if ab:
                    ab(arm)
                start = time.ticks_us()
                result = convert(out=out)
                elapsed = time.ticks_diff(time.ticks_us(), start)
                assert result is out
                if ab:
                    assert ab(2) == arm * 16 and ab() == arm, (name, arm, ab(2), ab())
                    hits += ab()
                if i >= 0:
                    timings.append(elapsed)
                digest = _digest(out.bytearray())
                if i == -3:
                    first = digest
                assert digest == first
            psnr = _quality(src.bytearray(), out.bytearray(), gray)
            assert psnr > 25 and source_hash == _digest(encoded.bytearray())
            timings.sort()
            print('DECODE', name, arm if ab else 'default', hits, timings[(samples - 1) // 2],
                  timings[(95 * samples - 1) // 100], psnr, digest)
        cases.append((encoded, out, convert, digest))

    # Partial MCU and color-to-luma conversion both require software.
    _, odd, dst, fn = _fixture(320, 238, False, image.JPEG_SUBSAMPLING_420)
    for arm in ((0, 1) if ab else (1,)):
        if ab:
            ab(arm)
        assert fn(out=dst) is dst
        assert cases[1][0].to_grayscale(out=cases[0][1]) is cases[0][1]
        if ab:
            assert not (ab(2) & 16)
        fallback = (_digest(dst.bytearray()), _digest(cases[0][1].bytearray()))
        if not arm:
            reference = fallback
        elif ab:
            assert reference == fallback
    print('FALLBACK_OK', *fallback)

    # Alternate formats to exercise driver state, scratch reuse and teardown.
    for i in range(loops):
        if i % 250 == 0:
            gc.collect()
            print('HEAP', i, gc.mem_free(), esp32.idf_heap_info(esp32.HEAP_DATA))
        encoded, out, convert, digest = cases[i % len(cases)]
        if ab:
            ab(1)
        assert convert(out=out) is out
        if ab:
            assert ab(2) == 16 and ab() == 1
        assert _digest(out.bytearray()) == digest
    gc.collect()
    print('DECODE_PASS', loops, gc.mem_free(), esp32.idf_heap_info(esp32.HEAP_DATA))


def run_camera(frames=30, step=1):
    import sensor
    ab = getattr(image, '_ab', None)
    sensor.reset()
    try:
        sensor.set_pixformat(sensor.RGB565)
        sensor.set_framesize(sensor.QVGA)
        sensor.skip_frames(time=600)
        out = image.Image(320, 240, image.RGB565)
        # Mode 4 uses the original IDF limited-range conversion. Rotate the
        # order, and encode once per capture with the same encoder settings.
        arms = (0, 4, 1) if ab else (1,)
        for i in range(-3, frames):
            if ab:
                ab(1)
            src = sensor.snapshot()
            jpg = src.to_jpeg(copy=True, quality=85, subsampling=image.JPEG_SUBSAMPLING_420)
            before = _digest(jpg.bytearray())
            for j in range(len(arms)):
                arm = arms[(i + j) % len(arms)]
                if ab:
                    ab(arm)
                start = time.ticks_us()
                assert jpg.to_rgb565(out=out) is out
                elapsed = time.ticks_diff(time.ticks_us(), start)
                if ab:
                    assert ab(2) == (16 if arm else 0) and ab() == int(bool(arm))
                if i >= 0:
                    psnr = _quality(src.bytearray(), out.bytearray(), False, step)
                    print('CAM', i, arm if ab else 'default', len(jpg.bytearray()), elapsed, psnr)
            assert before == _digest(jpg.bytearray())
            del src, jpg
        print('CAM_PASS')
    finally:
        sensor.shutdown()
