# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Append to device.py. Run run_jpeg_gc() alone, independently of the 138 operator cases."""

import micropython


def _memory_jpeg():
    stack = getattr(micropython, 'stack_use', None)
    tasks = getattr(esp32, 'idf_task_info', None)
    remaining = None
    if tasks:
        for task in tasks()[1]:
            if task[1] == 'mp_task':
                remaining = task[5]
    return [gc.mem_free(), gc.mem_alloc(), stack() if stack else None, remaining,
            esp32.idf_heap_info(esp32.HEAP_DATA)]


def run_jpeg_gc(n=100, budget_ms=110000):
    """Cross-check QVGA JPEG allocation, aliasing, latency and final GC costs."""
    if not (30 <= n <= 128 and 0 < budget_ms <= 240000 and gc.isenabled()):
        raise ValueError('sample count, budget or automatic GC')
    start = time.ticks_ms()
    tick, diff = time.ticks_us, time.ticks_diff
    w, h = 320, 240
    ab = getattr(image, '_ab', None)
    gc.collect()
    raw = Frame('rgb', w, h, seed(w * h * 2))
    ss = image.JPEG_SUBSAMPLING_420
    encoded = raw.im.to_jpeg(quality=40, subsampling=ss, copy=True)
    jpg = bytes(encoded.bytearray())
    raw.check(True)
    if not (1200 < len(jpg) < w * h and jpg[:2] == b'\xff\xd8' and jpg[-2:] == b'\xff\xd9'):
        raise ValueError('JPEG size or framing')
    gray = bytes(encoded.to_grayscale(copy=True).bytearray())
    rgb = bytes(encoded.to_rgb565(copy=True).bytearray())
    small = bytes(encoded.to_grayscale(copy=True, x_scale=0.125, y_scale=0.125).bytearray())
    if (len(gray), len(rgb), len(small)) != (w * h, 2 * w * h, 1200):
        raise ValueError('decoded reference length')
    # Full-sized in-place decoding will not fit the compressed source.
    rejected = 0
    for decode in (encoded.to_grayscale, encoded.to_rgb565):
        try:
            decode(copy=False)
        except OSError as exc:
            if 'fit in the frame buffer' not in str(exc):
                raise
            rejected += 1
    if rejected != 2 or encoded.format() != image.JPEG or encoded.bytearray() != jpg:
        raise ValueError('decode rejection or source')
    del decode, encoded
    gc.collect()
    print('S3JBEGIN', json.dumps(dict(elf=_elf(), freq=machine.freq(), n=n, budget=budget_ms,
                                      diagnostic=ab is not None, rejected=rejected, jpg_bytes=len(jpg),
                                      sha=[_digest(x) for x in (raw.initial, jpg, gray, rgb, small)],
                                      threshold=gc.threshold() if hasattr(gc, 'threshold') else None)))

    def phase(operation, copy, every):
        if operation == 'encode':
            original, reference = raw.initial, jpg
            fmt, dst = image.RGB565, image.JPEG
            invoke = lambda src: src.to_jpeg(quality=40, subsampling=ss, copy=copy)
        else:
            original = jpg
            fmt = image.JPEG
            dst = image.RGB565 if operation == 'rgb' else image.GRAYSCALE
            if operation == 'small':
                reference = small
                invoke = lambda src: src.to_grayscale(copy=copy, x_scale=0.125, y_scale=0.125)
            elif operation == 'gray':
                reference = gray
                invoke = lambda src: src.to_grayscale(copy=copy)
            else:
                reference = rgb
                invoke = lambda src: src.to_rgb565(copy=copy)
        shape = (40, 30, dst) if operation == 'small' else (w, h, dst)
        buf = raw.buf[:len(original)]
        guard = raw.buf[len(original):len(original) + 16] if fmt == image.JPEG else raw.hi
        guard[:] = GUARD
        addr = uctypes.addressof(buf)
        samples, prep, manual, free_delta = ([0] * n for _ in range(4))
        gc.collect()
        for i in range(-3, n):
            if diff(time.ticks_ms(), start) >= budget_ms:
                raise RuntimeError('JPEG time budget')
            if i == 0:
                gc.collect()
                before = _memory_jpeg()
                gc.collect()
                free_start = gc.mem_free()
                begin = tick()
            if i > 0 and every and not i % every:
                t = tick()
                gc.collect()
                manual[i] = diff(tick(), t)
            t = tick()
            buf[:] = original
            src = image.Image(w, h, fmt, buffer=buf)
            setup = diff(tick(), t)
            if ab:
                ab(1)
            free = gc.mem_free()
            t = tick()
            result = invoke(src)
            elapsed = diff(tick(), t)
            change = gc.mem_free() - free
            if ab and (ab() != 0 or ab(2) != 0):
                raise ValueError('unexpected CP3')
            if i >= 0:
                prep[i], samples[i], free_delta[i] = setup, elapsed, change
            data = result.bytearray()
            if (result.width(), result.height(), result.format()) != shape or data != reference:
                raise ValueError('JPEG ' + operation)
            if copy:
                if src.format() != fmt or buf != original or uctypes.addressof(data) == addr:
                    raise ValueError('JPEG copy')
            elif src.format() != dst or uctypes.addressof(data) != addr:
                raise ValueError('JPEG alias')
            raw.check()
            if guard != GUARD:
                raise ValueError('JPEG guard')
            del result, src, data
        loop_us = diff(tick(), begin)
        free_stop = gc.mem_free()
        t = tick()
        gc.collect()
        drain = diff(tick(), t)
        free_end = gc.mem_free()
        after = _memory_jpeg()
        print('S3J', json.dumps(dict(op=operation, copy=copy, every=every, n=n, us=samples, prep=prep,
                                     manual=manual, drain=drain, loop=loop_us, delta=free_delta,
                                     free=[free_start, free_stop, free_end], memory=[before, after],
                                     sha=_digest(reference), checked=n, hits=0 if ab else None)))

    for task in (('encode', True, 0), ('encode', False, 0), ('gray', True, 0), ('rgb', True, 0),
                 ('gray', True, 16), ('rgb', True, 16), ('small', True, 0), ('small', False, 0)):
        phase(*task)
    print('S3JEND', 8, n, diff(time.ticks_ms(), start))
