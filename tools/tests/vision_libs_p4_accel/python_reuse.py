# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""RAM-only MicroPython regression test for default YUV422 colors and reusable outputs."""

import gc
import image


def reject(call):
    try:
        call()
    except (ValueError, TypeError):
        return
    raise AssertionError("invalid output accepted")


def check_yuv():
    rgb = image.Image(32, 8, image.RGB565)
    gray = image.Image(32, 8, image.GRAYSCALE)
    crop = image.Image(3, 8, image.RGB565)
    for phase in (0, 1):
        # Full-range red and blue chroma pairs in YUYV and YVYU order.
        row = bytes((76, 85, 76, 255, 29, 255, 29, 107) if phase == 0 else
                    (76, 255, 76, 85, 29, 107, 29, 255))
        pixels = bytearray(row * 64)
        src = image.Image(32, 8, image.YUV422 | (phase << 8), buffer=pixels)
        assert src.to_rgb565(out=rgb) is rgb
        assert rgb.bytearray() == b'\x00\xf8\x00\xf8\x1f\x00\x1f\x00' * 64
        assert src.to_grayscale(out=gray) is gray
        assert gray.bytearray() == bytes((76, 76, 29, 29)) * 64
        assert src.to_rgb565(roi=(1, 0, 3, 8), out=crop) is crop
        assert crop.bytearray() == b'\x00\xf8\x1f\x00\x1f\x00' * 8
        saved = bytes(rgb.bytearray())
        alias = image.Image(32, 8, image.RGB565, buffer=pixels)
        reject(lambda: src.to_rgb565(out=alias))
        reject(lambda: src.to_rgb565(out=gray))
        reject(lambda: src.to_rgb565(out=rgb, x_scale=2))
        reject(lambda: src.to_rgb565(out=rgb, alpha=127))
        assert pixels == row * 64 and rgb.bytearray() == saved


def check_jpeg(fmt, sampling, w, h):
    initial = bytes((i * 37 + 53) & 255 for i in range(w * h * (1 if fmt == image.GRAYSCALE else 2)))
    pixels = bytearray(initial)
    src = image.Image(w, h, fmt, buffer=pixels)
    encoded = src.to_jpeg(copy=True, quality=40, subsampling=sampling)
    expected = bytes(encoded.bytearray())
    n = len(expected)
    assert expected[:2] == b'\xff\xd8' and expected[-2:] == b'\xff\xd9'
    storage = bytearray(b'\xa5' * (n + 2))
    exact = memoryview(storage)[1:n + 1]
    reject(lambda: src.to_jpeg(quality=40, subsampling=sampling, out=exact[:-1]))
    reject(lambda: src.to_jpeg(out=bytearray()))
    reject(lambda: src.to_jpeg(out=memoryview(expected)))
    reject(lambda: src.to_jpeg(out=memoryview(pixels)[1:]))
    reject(lambda: src.to_jpeg(out=exact, roi=(0, 0, 8, 8)))
    reject(lambda: src.to_jpeg(out=exact, quality=0))
    assert storage == b'\xa5' * (n + 2) and pixels == initial
    assert src.compress(quality=40, subsampling=sampling, out=exact) == n
    assert storage == b'\xa5' + expected + b'\xa5'
    gc.collect()
    assert src.to_jpeg(quality=40, subsampling=sampling, copy=True, out=storage) == n
    assert storage[:n] == expected and storage[n:] == expected[-1:] + b'\xa5'
    assert src.format() == fmt and pixels == initial and encoded.bytearray() == expected


def run():
    check_yuv()
    for width, height in ((64, 48), (63, 47)):
        check_jpeg(image.GRAYSCALE, image.JPEG_SUBSAMPLING_AUTO, width, height)
        for sampling in (image.JPEG_SUBSAMPLING_420, image.JPEG_SUBSAMPLING_422, image.JPEG_SUBSAMPLING_444):
            check_jpeg(image.RGB565, sampling, width, height)
    print("OUTPUT_REUSE_PASS")
