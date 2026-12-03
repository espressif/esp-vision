# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Device fixture for legacy full-frame color conversion storage."""

import binascii
import gc
import image
import machine
import uctypes
import ujson

WIDTH = 320
HEIGHT = 240


def heap():
    return (gc.mem_free(), gc.mem_alloc())


def rgb(gray):
    return gray.to_rgb565(copy=True)


def fill(gray, value):
    gray.draw_rectangle((0, 0, WIDTH, HEIGHT), color=value, fill=True)


def escaped_views(gray):
    a = rgb(gray)
    b = rgb(gray)
    c = rgb(gray)
    return a.bytearray(), memoryview(b)[0:8], memoryview(c.bytearray())[0:8]


def verify_views(gray):
    pixels, direct, nested = escaped_views(gray)
    gc.collect()
    assert type(pixels) is bytearray
    original = bytes(pixels[:8])
    assert bytes(direct) == bytes(nested) == original
    first, second = original[0], original[1]
    pixels[0:2] = bytes((first ^ 1, second ^ 1))
    assert bytes(direct) == bytes(nested) == original

    output = rgb(gray)
    existing = memoryview(output)[0:8]
    writable = output.bytearray()
    writable[0:2] = bytes((first ^ 1, second ^ 1))
    expected = bytes(existing)
    assert expected[0] == first ^ 1 and expected[1] == second ^ 1
    writable.append(6)
    writable[0] = first
    resized = output.bytearray()
    resized[0:2] = b"frame"
    resized[0] = first
    gc.collect()
    assert bytes(existing) == expected
    return binascii.crc32(pixels), bytes(existing)


def verify_live_frames(gray):
    frames = []
    for level in (35, 97, 181):
        fill(gray, level)
        frames.append(rgb(gray))
    owners = [frame.bytearray() for frame in frames]
    addresses = [uctypes.addressof(owner) for owner in owners]
    checksums = [binascii.crc32(owner) for owner in owners]
    assert len(set(addresses)) == len(set(checksums)) == 3
    gc.collect()
    assert [binascii.crc32(owner) for owner in owners] == checksums
    owners[2][0] ^= 1
    assert [binascii.crc32(owner) for owner in owners[:2]] == checksums[:2]

    reused = image.Image(WIDTH, HEIGHT, image.GRAYSCALE)
    reused_address = uctypes.addressof(reused.bytearray())
    legacy = frames[0].to_grayscale(copy=True)
    assert frames[0].to_grayscale(copy=True, out=reused) is reused
    assert uctypes.addressof(reused.bytearray()) == reused_address
    assert legacy.bytearray() == reused.bytearray()
    return checksums


def verify_palette_out():
    gray = image.Image(41, 5, image.GRAYSCALE)
    for y in range(gray.height()):
        for x in range(gray.width()):
            gray.set_pixel(x, y, (x * 37 + y * 17) & 255)
    bitmap = gray.copy().binary([(64, 190)], to_bitmap=True)
    roi = (5, 1, 32, 3)
    palette_bytes = bytearray(512)
    for index in range(256):
        palette_bytes[2 * index] = (index * 61) & 255
        palette_bytes[2 * index + 1] = (index * 17) & 255
    palette = image.Image(256, 1, image.RGB565, buffer=palette_bytes)
    output = image.Image(roi[2], roi[3], image.RGB565)
    pixels = output.bytearray()
    address = uctypes.addressof(pixels)
    for source in (gray, bitmap):
        expected = source.to_rgb565(roi=roi, copy=True, color_palette=palette)
        assert source.to_rgb565(roi=roi, color_palette=palette, out=output) is output
        assert uctypes.addressof(output.bytearray()) == address
        assert expected.bytearray() == pixels


def verify_bayer_out():
    source = image.Image(17, 13, image.BAYER)
    raw = source.bytearray()
    for i in range(len(raw)):
        raw[i] = (i * 19 + i // 17 * 37) & 255
    source_crc = binascii.crc32(raw)
    roi = (3, 2, 11, 9)
    output = image.Image(roi[2], roi[3], image.RGB565)
    pixels = output.bytearray()
    address = uctypes.addressof(pixels)
    reference = source.to_rgb565(roi=roi, copy=True).bytearray()
    gc.collect()
    assert source.to_rgb565(roi=roi, out=output) is output
    assert reference == pixels
    assert uctypes.addressof(output.bytearray()) == address
    assert binascii.crc32(raw) == source_crc


def check_storage():
    gray = image.Image(WIDTH, HEIGHT, image.GRAYSCALE)
    gc.collect()
    before = heap()
    # Retain alternating small objects through the operation to leave holes.
    fragments = [bytearray(2048) for _ in range(96)]
    for i in range(0, len(fragments), 2):
        fragments[i] = None
    gc.collect()
    fragmented = heap()
    checksums = verify_live_frames(gray)
    aliases_crc, sample_bytes = verify_views(gray)
    verify_palette_out()
    verify_bayer_out()
    del fragments
    gc.collect()
    return {"name": "image-conversion-gc-lifetime", "before": before, "fragmented": fragmented,
            "after": heap(), "live_frame_crc": checksums, "alias_crc": aliases_crc,
            "sample": list(sample_bytes)}


def run_check(group):
    if group == "environment":
        result = {"name": group, "freq": machine.freq(), "heap": heap()}
    elif group == "frame-lifetime":
        result = check_storage()
    else:
        raise ValueError(group)
    print("PIEBENCH " + ujson.dumps(result))
