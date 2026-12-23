# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Append run_camera() for a bounded P4X-EYE foreground run.

The sensor streams while the VM performs blocking operations on owned buffers.
Only the on-board LCD receives pixels. LCD writes check the API, not the panel.
idf_8bit reports each IDF region as (size, free, largest, low since boot).
Production builds report no dispatch mask. A diagnostic build may expose _ab.
"""

import display
import esp32
import gc
import image
import json
import sensor
import time
import uctypes


class _CameraBuffer:
    def __init__(self):
        n = 640 * 480 * 2
        self.raw = bytearray(n + 160)
        offset = 16 + ((-uctypes.addressof(self.raw) - 16) & 127)
        view = memoryview(self.raw)
        self.pixels = view[offset:offset + n]
        self.left = view[offset - 16:offset]
        self.right = view[offset + n:offset + n + 16]
        self.left[:] = self.right[:] = b'\xa5' * 16
        if uctypes.addressof(self.pixels) & 127:
            raise ValueError('VGA alignment')
        self.im = image.Image(640, 480, image.RGB565, buffer=self.pixels)

    def check(self):
        if self.left != b'\xa5' * 16 or self.right != b'\xa5' * 16:
            raise ValueError('VGA guard')


def _camera_stats(samples):
    values = sorted(samples)
    return [values[(len(values) - 1) // 2], values[(95 * len(values) - 1) // 100], values[-1]]


def run_camera(cycles=3, frames=30, budget_ms=85000, probe_gc=False):
    if min(cycles, frames, budget_ms) <= 0:
        raise ValueError('positive counts and budget required')
    start = time.ticks_ms()
    gc.collect()
    initial = gc.mem_free()
    src, dst = _CameraBuffer(), _CameraBuffer()
    fill = b'\x67\x39' * (640 * 480)
    ab = getattr(image, '_ab', None)

    def check_time():
        if time.ticks_diff(time.ticks_ms(), start) >= budget_ms:
            raise RuntimeError('camera time budget')

    def measure(phase, count, lcd=None):
        names = ['fill', 'draw', 'jpeg']
        if lcd is not None:
            names += ['snapshot', 'lcd']
        times = {name: [] for name in names}
        masks = {}
        hits = {}

        def record(name, expected):
            mask = ab(2)
            masks[name] = masks.get(name, 0) | mask
            if mask != expected:
                raise ValueError('unexpected dispatch %s %d' % (name, mask))
            hits[name] = hits.get(name, 0) + 1

        minimum = gc.mem_free()
        collections = []
        spikes = []
        manual = []
        monitor = probe_gc and lcd is not None
        for i in range(count):
            check_time()
            if lcd is not None:
                t = time.ticks_us()
                frame = sensor.snapshot(src.pixels)
                times['snapshot'].append(time.ticks_diff(time.ticks_us(), t))
                if frame.width() != 640 or frame.height() != 480 or frame.format() != image.RGB565:
                    raise ValueError('snapshot metadata')
                if not i and src.pixels == seed:
                    raise ValueError('snapshot did not replace seed')
            if ab:
                ab(1)
            t = time.ticks_us()
            dst.im.draw_rectangle(0, 0, 640, 480, color=0x3967, fill=True)
            times['fill'].append(time.ticks_diff(time.ticks_us(), t))
            if ab:
                record('fill', 1 if lcd is not None else 2)
            if dst.pixels != fill:
                raise ValueError('VGA fill')
            if ab:
                ab(1)
            t = time.ticks_us()
            dst.im.draw_image(src.im, alpha=255)
            times['draw'].append(time.ticks_diff(time.ticks_us(), t))
            if ab:
                record('draw', 1 if lcd is not None else 2)
            if dst.pixels != src.pixels or (lcd is None and src.pixels != seed):
                raise ValueError('VGA opaque copy')
            if lcd is not None:
                t = time.ticks_us()
                lcd.write(dst.im)
                times['lcd'].append(time.ticks_diff(time.ticks_us(), t))
            if ab:
                ab(1)
            if monitor:
                # Compare alternating cycles. Explicit GC stays outside the
                # JPEG timer and is reported separately, including its cost.
                if cycle % 2 and i % 16 == 0:
                    t = time.ticks_us()
                    gc.collect()
                    manual.append(time.ticks_diff(time.ticks_us(), t))
                free = gc.mem_free()
            t = time.ticks_us()
            encoded = dst.im.to_jpeg(quality=40, subsampling=image.JPEG_SUBSAMPLING_420, copy=True)
            duration = time.ticks_diff(time.ticks_us(), t)
            times['jpeg'].append(duration)
            if monitor:
                delta = gc.mem_free() - free
                if delta > 0:
                    collections.append([i, duration, delta])
                if duration >= 50000:
                    spikes.append([i, duration, delta])
            if ab:
                record('jpeg', 4)
            data = encoded.bytearray()
            if data[:2] != b'\xff\xd8' or data[-2:] != b'\xff\xd9' or src.pixels != dst.pixels:
                raise ValueError('JPEG markers or source')
            if i == 0 or i == count - 1:
                decoded = encoded.to_rgb565(copy=True)
                if decoded.width() != 640 or decoded.height() != 480 or decoded.format() != image.RGB565:
                    raise ValueError('JPEG decode')
                del decoded
            src.check()
            dst.check()
            minimum = min(minimum, gc.mem_free())
            del data, encoded
        check_time()
        if monitor:
            print('CAMGC', json.dumps(dict(cycle=cycle, free_increases=collections,
                                           over_50ms=spikes, explicit_gc_us=manual)))
        print('CAMERA', json.dumps(dict(phase=phase, cycle=cycle, frames=count, gc_free_min_sample=minimum,
                                        idf_8bit=esp32.idf_heap_info(esp32.HEAP_DATA),
                                        mask_union=masks, checked_calls=hits, p50_p95_max_us={k: _camera_stats(times[k]) for k in names})))

    # Identical synthetic inputs before start and after shutdown, including
    # the second and subsequent cycles. Stream images never leave the device.
    seed = bytes(range(256)) * (640 * 480 * 2 // 256)
    print('CAMBEGIN', cycles, frames, budget_ms, initial)
    for cycle in range(cycles):
        check_time()
        src.pixels[:] = seed
        gc.collect()
        before = gc.mem_free()
        measure('before', 3)
        lcd = None
        try:
            lcd = display.Display()
            sensor.reset()
            sensor.set_pixformat(sensor.RGB565)
            sensor.set_framesize(sensor.VGA)
            sensor.skip_frames(n=3)
            measure('stream', frames, lcd)
        finally:
            try:
                sensor.shutdown()
            finally:
                if lcd is not None:
                    lcd.deinit()
        lcd = None
        src.pixels[:] = seed
        measure('after', 3)
        gc.collect()
        print('CAMSTOP', cycle, before, gc.mem_free())
    print('CAMEND', cycles, cycles * frames, time.ticks_diff(time.ticks_ms(), start))
