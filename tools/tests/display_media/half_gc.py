# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""P4X-EYE mixed load. Include automatic collections and the final sweep."""
import binascii
import gc
import esp32
import h264
import image
import time


def stats(samples):
    values = sorted(samples)
    return [values[(len(values) * p - 1) // 100] for p in (50, 95, 100)]


def run(frame, dst, reuse, count=100):
    encoder = h264.H264Encoder(320, 240)
    copy_us = [0] * count
    encode_us = [0] * count
    pair_us = [0] * count
    view = frame.bytearray()
    frame.clear()
    for i in range(0, 320, 16):
        frame.draw_rectangle((i, 0, 12, 240), color=(i & 255, 255 - (i & 255), 128), fill=True)
    try:
        gc.collect()
        initial = gc.mem_alloc()
        start = time.ticks_us()
        for i in range(count):
            frame.draw_rectangle((i, 96, 24, 20), color=(255, 255, 0), fill=True)
            begin = time.ticks_us()
            if reuse:
                thumb = frame.copy(x_scale=0.5, y_scale=0.5, out=dst)
            else:
                thumb = frame.copy(x_scale=0.5, y_scale=0.5)
            middle = time.ticks_us()
            packet = encoder.encode(frame)
            end = time.ticks_us()
            assert (thumb is dst) == reuse and len(packet) > 3
            copy_us[i] = time.ticks_diff(middle, begin)
            encode_us[i] = time.ticks_diff(end, middle)
            pair_us[i] = time.ticks_diff(end, begin)
            thumb = packet = None
        gc.collect()
        elapsed = time.ticks_diff(time.ticks_us(), start)
        retained = gc.mem_alloc() - initial
        return (reuse, stats(copy_us), stats(encode_us), stats(pair_us),
                elapsed // count, retained, binascii.crc32(view))
    finally:
        encoder.close()


def validate(frame, dst):
    # Compare every byte with the existing out= path and keep several frames live across GC.
    saved = []
    for i in range(8):
        frame.draw_rectangle((i * 30, 48, 16, 16), color=(0, i * 24, 255), fill=True)
        result = frame.copy(x_scale=0.5, y_scale=0.5)
        assert frame.copy(x_scale=0.5, y_scale=0.5, out=dst) is dst
        assert result.bytearray() == dst.bytearray()
        saved.append((result, binascii.crc32(dst.bytearray())))
    gc.collect()
    for result, checksum in saved:
        assert binascii.crc32(result.bytearray()) == checksum
    assert len(set(checksum for _, checksum in saved)) == 8
    print('HALF_CHECK', [checksum for _, checksum in saved])


def free_psram():
    # The P4X-EYE PSRAM region is larger than any internal RAM region.
    return max(esp32.idf_heap_info(esp32.HEAP_DATA))[1]


def memory(frame):
    # Sample separately so heap walks do not distort the timed loop.
    encoder = h264.H264Encoder(320, 240)
    try:
        gc.collect()
        initial = low = free_psram()
        peak = start = gc.mem_alloc()
        for _ in range(100):
            thumb = frame.copy(x_scale=0.5, y_scale=0.5)
            packet = encoder.encode(frame)
            peak = max(peak, gc.mem_alloc())
            low = min(low, free_psram())
            thumb = packet = None
        gc.collect()
        print('HALF_MEMORY', 'sampled_mp_growth', peak - start,
              'sampled_psram_growth', initial - low, 'psram_after_gc', initial - free_psram())
    finally:
        encoder.close()


def main():
    assert gc.isenabled()
    frame = image.Image(320, 240, image.RGB565)
    dst = image.Image(160, 120, image.RGB565)
    results = [run(frame, dst, reuse) for reuse in (False, True, True, False)]
    memory(frame)
    validate(frame, dst)
    for reuse, copy, encode, pair, per_frame, retained, crc in results:
        print('HALF', reuse, 'copy', copy, 'encode', encode, 'pair', pair,
              'us_per_frame', per_frame, 'retained', retained, 'source', crc)
    print('HALF_GC_PASS')


main()
