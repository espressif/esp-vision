# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Append to device.py, then append run_soak() or run_camera()."""


def _verify(ab, expected):
    if ab and (ab() != expected or ab(2) != int(expected != 0)):
        raise ValueError('unexpected CP3 dispatch')


def _check_time(start, budget_ms):
    if time.ticks_diff(time.ticks_ms(), start) >= budget_ms:
        raise RuntimeError('test budget')


def _memory(tag, at):
    gc.collect()
    print(tag, json.dumps(dict(at=at, free=gc.mem_free(),
                               heaps=esp32.idf_heap_info(esp32.HEAP_DATA))))


def run_soak(n=1000, budget_ms=110000):
    """Check five CP3 paths plus misaligned RGB565 arithmetic on fixed buffers."""
    ab = getattr(image, '_ab', None)
    print('S3SOAKBEGIN', _elf(), machine.freq(), n, int(ab is not None))
    start = time.ticks_ms()
    w, h = 160, 48
    g = Frame('gray', w, h, seed(w * h))
    x = Frame('rgb', w, h, seed(2 * w * h))
    r = Frame('rgb', w, h, seed(2 * w * h, True))
    shifted = Frame('rgb', w, h, x.initial, 2)
    ops = (
        ('xor', x, lambda: x.im.b_xor(r.im), 1),
        ('add', x, lambda: x.im.add(r.im), 1),
        ('gray', x, lambda: x.im.to_grayscale(out=g.im), h),
        ('median', g, lambda: g.im.median(1), h),
        ('erode', g, lambda: g.im.erode(1, threshold=4), h),
        ('offset', shifted, lambda: shifted.im.add(r.im), 0),
    )
    reference = [None] * len(ops)
    counts = [0] * len(ops)
    for i in range(-3, n):
        _check_time(start, budget_ms)
        if i >= 0 and not i % 250:
            _memory('S3SOAK', i)
        for k, (name, src, call, expected) in enumerate(ops):
            src.buf[:] = src.initial
            if ab:
                ab(1)
            result = call()
            _verify(ab, expected)
            if i >= 0 and ab:
                counts[k] += ab()
            if name == 'gray':
                src.check(True)
                dst = g
            else:
                dst = src
            if reference[k] is None:
                reference[k] = bytes(dst.buf)
            if result is not dst.im or dst.buf != reference[k]:
                raise ValueError('unstable ' + name)
            dst.check()
            r.check(True)
    if reference[1] != reference[-1]:
        raise ValueError('offset add')
    _memory('S3SOAK', n)
    print('S3SOAKEND', json.dumps(dict(n=n, hits=counts if ab else None, sha=[_digest(r) for r in reference],
                                       elapsed_ms=time.ticks_diff(time.ticks_ms(), start))))


def run_camera(cycles=3, frames=30, budget_ms=110000):
    """Check CP3 and fallback with the S3-EYE camera and local display. No files or preview."""
    import display
    import sensor
    ab = getattr(image, '_ab', None)
    print('S3CAMBEGIN', _elf(), machine.freq(), cycles, frames, int(ab is not None))
    start = time.ticks_ms()
    w, h = 160, 120
    size = 2 * w * h
    src = Frame('rgb', w, h, seed(size))
    dst = Frame('rgb', w, h, seed(size, True))
    fallback = Frame('rgb', w, h, dst.initial, 2)
    zero = Frame('rgb', w, h, bytes(size))

    def measure(cycle, phase, count, lcd=None):
        samples = dict(add=[], offset=[])
        if lcd:
            samples['capture'] = []
            samples['lcd'] = []
        for i in range(count):
            _check_time(start, budget_ms)
            if lcd:
                t = time.ticks_us()
                frame = sensor.snapshot(src.buf)
                samples['capture'].append(time.ticks_diff(time.ticks_us(), t))
                if frame.width() != w or frame.height() != h or frame.format() != image.RGB565:
                    raise ValueError('camera metadata')
                if not i and src.buf == src.initial:
                    raise ValueError('camera buffer')
            for name, target, expected in (('add', dst, 1), ('offset', fallback, 0)):
                target.buf[:] = src.buf
                if ab:
                    ab(1)
                t = time.ticks_us()
                target.im.add(zero.im)
                samples[name].append(time.ticks_diff(time.ticks_us(), t))
                _verify(ab, expected)
                if target.buf != src.buf:
                    raise ValueError(name)
                target.check()
            zero.check(True)
            src.check()
            if lcd:
                t = time.ticks_us()
                lcd.write(dst.im)
                samples['lcd'].append(time.ticks_diff(time.ticks_us(), t))
        print('S3CAM', json.dumps(dict(cycle=cycle, phase=phase, n=count, checked=count if ab else None,
                                       stats={op: _stats(t) for op, t in samples.items()})))

    for i in range(cycles):
        src.buf[:] = src.initial
        measure(i, 'before', 3)
        lcd = None
        try:
            lcd = display.Display()
            sensor.reset()
            sensor.set_pixformat(sensor.RGB565)
            sensor.set_framesize(sensor.QQVGA)
            sensor.skip_frames(n=3)
            measure(i, 'stream', frames, lcd)
        finally:
            try:
                sensor.shutdown()
            finally:
                if lcd is not None:
                    lcd.deinit()
        src.buf[:] = src.initial
        measure(i, 'after', 3)
        _memory('S3STOP', i)
    _check_time(start, budget_ms)
    print('S3CAMEND', cycles, cycles * frames, time.ticks_diff(time.ticks_ms(), start))
