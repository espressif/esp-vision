# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
# Append after python_ab.py, then append run_ppa(30, (0, 1, 3)).
# 0 = CPU control, 1 = candidate, 3 = legacy preference (instrumented build only).
# Each position in hits/masks/p50/p95/exact/guard corresponds to that in arms.


def _ppa_case(row, start, limit):
    w, h, arms, n = row['w'], row['h'], row['arms'], row['n']
    op, variant = row['op'], row['variant']
    fmt = G if op.startswith('gray.') else R
    step = 1 if fmt == G else 2
    fill = op.endswith('.fill')
    flip = op.endswith('.vflip')
    sub = variant == 'roi'
    sw, sh = (w + 32, h + 16) if sub and flip else (w, h)
    dx, dy = (16, 3) if sub and not flip else (0, 0)
    sx, sy = ((16, 5) if flip else (8, 4)) if sub else (0, 0)
    rw, rh = (w - 32, h - 8) if sub and not flip else (w, h)
    if variant == 'small':
        rw, rh = 160, 48
    if variant == 'short2':
        rw, rh = 63 // step, 48
    if variant == 'strip':
        dx, rw = 7, w - 26
    roi = (sx, sy, rw, rh)
    row['src_roi'] = None if fill else roi
    row['dst_roi'] = (dx, dy, rw, rh)
    row['bytes'] = rw * rh * step
    dst = Frame(fmt, w, h, 53, 2 if variant in ('dst2', 'short2') else 0)
    target = dst.wrap()
    if fill:
        src = None
        color = 117 if fmt == G else 0x3967
        pixel = b'\x75' if fmt == G else b'\x67\x39'
        line = pixel * rw
        invoke = lambda: target.draw_rectangle(dx, dy, rw, rh, color=color, fill=True)
    else:
        src = Frame(fmt, sw, sh, 37, 2 if variant == 'src2' else 0)
        source = src.wrap()
        if flip:
            if sub:
                invoke = lambda: source.copy(roi=roi, hint=image.VFLIP, out=target)
            else:
                invoke = lambda: source.copy(hint=image.VFLIP, out=target)
        elif sub:
            invoke = lambda: target.draw_image(source, dx, dy, roi=roi, alpha=255)
        else:
            invoke = lambda: target.draw_image(source, alpha=255)

    # Independent byte oracle. Pixels outside the write window stay nonuniform.
    golden = bytearray(dst.initial)
    for y in range(rh):
        if not fill:
            src_y = sy + (rh - y - 1 if flip else y)
            i = (sw * src_y + sx) * step
            line = src.initial[i:i + rw * step]
        j = (w * (dy + y) + dx) * step
        golden[j:j + rw * step] = line
    row['sha'] = digest(golden)
    count = len(arms)
    times = [[] for _ in arms]
    masks = [[] for _ in arms]
    hits = [[] for _ in arms]
    exact = [True] * count
    guards = [True] * count
    inputs = [True] * count
    diagnostic = arms != (None,)
    gc.collect()
    for i in range(-3, n):
        if time.ticks_diff(time.ticks_ms(), start) >= limit:
            raise RuntimeError('PPA budget exceeded')
        for p in range(count):
            # Balanced starting arms. Reverse the order on alternate rounds.
            k = (i + (-p if i % 2 and count > 2 else p)) % count
            dst.buf[:] = dst.initial
            if diagnostic:
                image._ab(arms[k])
            t = time.ticks_us()
            result = invoke()
            elapsed = time.ticks_diff(time.ticks_us(), t)
            if diagnostic:
                calls, mask = image._ab(), image._ab(2)
            if i >= 0:
                times[k].append(elapsed)
                if diagnostic:
                    hits[k].append(calls)
                    masks[k].append(mask)
            # MicroPython memoryview equality uses memcmp without temporary copies.
            if result is not target or dst.buf != golden:
                if exact[k]:
                    row['bad_sha_' + str(arms[k])] = digest(dst.buf)
                exact[k] = False
            if dst.lo != GUARD or dst.hi != GUARD:
                guards[k] = False
            if src:
                if src.lo != GUARD or src.hi != GUARD:
                    guards[k] = False
                if src.buf != src.initial:
                    inputs[k] = False
                    src.buf[:] = src.initial
            if not guards[k]:
                raise RuntimeError('guard damaged on arm ' + str(arms[k]))
    row['p50'] = [sorted(v)[(n - 1) // 2] for v in times]
    row['p95'] = [sorted(v)[(95 * n - 1) // 100] for v in times]
    if diagnostic:
        row['hits'] = [[min(v), max(v)] for v in hits]
        row['masks'] = [[min(v), max(v)] for v in masks]
    if not diagnostic:
        row['samples_us'] = times[0]
    row['exact'] = exact
    row['guard'] = guards
    row['input_ok'] = inputs
    row['status'] = 'pass' if all(exact) and all(inputs) and all(guards) else 'mismatch'


def run_ppa(n=30, arms=(0, 1), only='', controls=9, budget_ms=165000):
    assert n > 0 and controls > 0 and arms in ((0, 1), (0, 1, 3))
    start = time.ticks_ms()
    done = failed = 0
    print('PPABEGIN', machine.freq(), arms, n, controls)
    try:
        for variant in ('full', 'roi', 'dst2', 'src2', 'strip'):
            for w, h in ((320, 240), (480, 480), (640, 480), (640, 560), (640, 576), (640, 640)):
                for op in ('gray.fill', 'rgb.fill', 'rgb.draw', 'gray.vflip', 'rgb.vflip'):
                    if variant == 'strip' and not op.endswith('.fill'):
                        continue
                    if h > 480 and (op != 'gray.fill' or variant not in ('full', 'roi')):
                        continue
                    if variant == 'src2' and op.endswith('.fill'):
                        continue
                    name = '%s.%dx%d.%s' % (op, w, h, variant)
                    if only and only not in name:
                        continue
                    gc.collect()
                    row = dict(name=name, op=op, w=w, h=h, arms=arms, variant=variant,
                               n=n if variant in ('full', 'roi', 'strip') else min(controls, n))
                    try:
                        _ppa_case(row, start, budget_ms)
                    except Exception as exc:
                        row['status'] = 'error'
                        row['error'] = repr(exc)
                    finally:
                        image._ab(1)
                    done += 1
                    failed += row['status'] != 'pass'
                    print('PPAAB', json.dumps(row))
                    if time.ticks_diff(time.ticks_ms(), start) >= budget_ms:
                        print('PPAINCOMPLETE', done, failed)
                        return
    finally:
        image._ab(1)
    print('PPAEND', done, failed, time.ticks_diff(time.ticks_ms(), start))


def run_production(budget_ms=155000, diagnostic=False, fill_controls=False):
    """Run the same cases on separate firmware images without diagnostic hooks."""
    import esp32
    if hasattr(image, '_ab') != diagnostic:
        raise ValueError('wrong firmware for this benchmark')
    arms = (0, 1) if diagnostic else (None,)
    start = time.ticks_ms()
    count = 0
    cases = (
        ('gray.fill', 320, 240, 'small', 100),
        ('rgb.fill', 320, 240, 'small', 100),
        ('gray.fill', 320, 240, 'full', 100),
        ('rgb.fill', 320, 240, 'full', 100),
        ('rgb.draw', 320, 240, 'full', 100),
        ('rgb.vflip', 320, 240, 'full', 100),
        ('rgb.draw', 320, 240, 'roi', 30),
        ('rgb.draw', 320, 240, 'src2', 30),
        ('rgb.fill', 320, 240, 'strip', 30),
        ('rgb.fill', 320, 240, 'dst2', 30),
        ('rgb.fill', 480, 480, 'full', 30),
        ('rgb.draw', 480, 480, 'full', 30),
        ('rgb.draw', 480, 480, 'roi', 30),
        ('rgb.vflip', 480, 480, 'full', 30),
        ('rgb.vflip', 480, 480, 'dst2', 30),
        ('gray.fill', 640, 480, 'full', 30),
        ('gray.fill', 640, 480, 'dst2', 30),
        ('gray.fill', 640, 576, 'roi', 30),
        ('gray.fill', 640, 640, 'full', 30),
    ) if not fill_controls else (
        ('gray.fill', 320, 240, 'small', 100),
        ('rgb.fill', 320, 240, 'small', 100),
        ('gray.fill', 320, 240, 'short2', 100),
        ('rgb.fill', 320, 240, 'short2', 100),
        ('rgb.fill', 320, 240, 'dst2', 100),
        ('gray.fill', 640, 480, 'dst2', 100),
        ('rgb.fill', 480, 480, 'dst2', 100),
        ('gray.fill', 640, 640, 'dst2', 100),
        ('gray.fill', 63, 48, 'dst2', 100),
        ('gray.fill', 64, 48, 'dst2', 100),
        ('rgb.fill', 31, 48, 'dst2', 100),
        ('rgb.fill', 32, 48, 'dst2', 100),
    )
    # The two Kconfig builds can share a version string. Read only the running
    # application's fixed ESP-IDF descriptor and bind timings to its ELF.
    header = bytearray(208)
    esp32.Partition(esp32.Partition.RUNNING).readblocks(0, header)
    if header[32:36] != b'\x32\x54\xcd\xab':
        raise ValueError('IDF application descriptor')
    print('PRODELF', binascii.hexlify(header[176:208]).decode())
    print('PRODBEGIN', machine.freq(), len(cases), esp32.idf_heap_info(esp32.HEAP_DATA))
    for op, w, h, variant, repeats in cases:
        gc.collect()
        row = dict(op=op, w=w, h=h, variant=variant, arms=arms, n=repeats,
                   name='%s.%dx%d.%s' % (op, w, h, variant))
        try:
            _ppa_case(row, start, budget_ms)
        finally:
            if diagnostic:
                image._ab(1)
        gc.collect()
        row['free'] = gc.mem_free()
        print('PROD', json.dumps(row))
        if row['status'] != 'pass':
            raise ValueError(row['name'])
        count += 1
    print('PRODEND', count, time.ticks_diff(time.ticks_ms(), start), esp32.idf_heap_info(esp32.HEAP_DATA))


def run_soak(n=1000, budget_ms=120000):
    """Alternate 480x480 fill, opaque overwrite and vertical flip with bounded memory."""
    import esp32
    if n < 1:
        raise ValueError('positive count required')
    src = Frame(R, 480, 480)
    dst = Frame(R, 480, 480, 53)
    source, target = src.wrap(), dst.wrap()
    filled = b'\x67\x39' * (480 * 480)
    reverse = bytearray(len(src.buf))
    for y in range(480):
        i = (479 - y) * 960
        reverse[y * 960:(y + 1) * 960] = src.initial[i:i + 960]
    ab = getattr(image, '_ab', None)
    start = time.ticks_ms()
    counts = [0, 0, 0]

    def checkpoint(at):
        gc.collect()
        print('SOAK', json.dumps(dict(at=at, gc_free=gc.mem_free(),
                                      heaps=esp32.idf_heap_info(esp32.HEAP_DATA))))

    for i in range(-3, n):
        if time.ticks_diff(time.ticks_ms(), start) >= budget_ms:
            raise RuntimeError('soak budget')
        if i >= 0 and i % 250 == 0:
            checkpoint(i)
        if ab:
            ab(1)
        target.draw_rectangle(0, 0, 480, 480, color=0x3967, fill=True)
        if dst.buf != filled:
            raise ValueError('fill')
        if ab and i >= 0 and ab(2) == PPA:
            counts[0] += 1
        if ab:
            ab(1)
        target.draw_image(source, alpha=255)
        if dst.buf != src.initial:
            raise ValueError('copy')
        if ab and i >= 0 and ab(2) == PPA:
            counts[1] += 1
        if ab:
            ab(1)
        source.copy(hint=image.VFLIP, out=target)
        if dst.buf != reverse or src.buf != src.initial:
            raise ValueError('flip or input')
        if ab and i >= 0 and ab(2) == PPA:
            counts[2] += 1
        src.guard()
        dst.guard()
    checkpoint(n)
    if ab and counts != [n, n, n]:
        raise ValueError('PPA dispatch')
    print('SOAKEND', n, counts if ab else None, time.ticks_diff(time.ticks_ms(), start))
