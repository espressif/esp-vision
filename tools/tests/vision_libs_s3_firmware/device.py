# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""ESP32-S3-EYE MicroPython foreground checks. Append run(), run_soak() or run_camera()."""

import sys

if sys.implementation.name == 'micropython':
    import binascii
    import esp32
    import gc
    import hashlib
    import image
    import json
    import machine
    import time
    import uctypes

LOGIC = ('and', 'nand', 'or', 'nor', 'xor', 'xnor')
MATH = ('add', 'sub', 'rsub', 'min', 'max', 'difference')
MORPH = ('erode', 'dilate', 'open', 'close', 'top_hat', 'black_hat')
GUARD = b'\xa5' * 16


def cases(invert=False):
    # Format, Python method, variant, width, height, completed CP3 calls per invocation.
    for fmt in ('gray', 'rgb'):
        for op in ('invert', 'negate'):
            yield fmt, op, 'aligned', 160, 48, int(invert)
            yield fmt, op, 'offset', 160, 48, int(invert)
        if invert:
            continue
        for op in LOGIC:
            yield fmt, 'b_' + op, 'aligned', 160, 48, 1
            yield fmt, 'b_' + op, 'offset', 160, 48, 0
            yield fmt, op, 'alias', 160, 48, 1
        for op in MATH:
            yield fmt, op, 'aligned', 160, 48, int(fmt == 'rgb')
            if fmt == 'rgb':
                yield fmt, op, 'offset', 160, 48, 0
                yield fmt, op, 'scalar', 160, 48, 0
        for op in ('b_xor', 'add'):
            yield fmt, op, 'mask', 160, 48, 0
        op = 'to_rgb565' if fmt == 'gray' else 'to_grayscale'
        yield fmt, op, 'out', 160, 48, 48
        yield fmt, op, 'copy', 160, 48, 48
        yield fmt, op, 'offset', 160, 48, 0
        yield fmt, op, 'odd', 159, 48, 0
        yield fmt, op, 'dst2', 160, 48, 0
    if invert:
        return
    for op in ('to_rainbow', 'to_ironbow'):
        yield 'gray', op, 'no_palette', 160, 48, 48
        yield 'gray', op, 'custom_palette', 160, 48, 0
    yield 'gray', 'find_edges', 'canny_flat', 160, 48, 0
    yield 'gray', 'find_edges', 'simple', 160, 48, 48
    yield 'gray', 'find_edges', 'offset', 160, 48, 0
    yield 'gray', 'b_xor', 'scalar', 160, 48, 0
    yield 'gray', 'b_or', 'tiny', 7, 1, 0
    yield 'rgb', 'add', 'tail', 159, 47, 1
    for op in ('median',) + MORPH:
        hits = 48 if op in ('median', 'erode', 'dilate') else 96
        yield 'gray', op, 'aligned', 160, 48, hits
        yield 'gray', op, 'offset', 160, 48, 48 if op in ('top_hat', 'black_hat') else 0
        yield 'gray', op, 'mask', 160, 48, 0
        if op != 'median':
            yield 'gray', op, 'sparse', 160, 48, hits
            yield 'rgb', op, 'aligned', 160, 48, 0
    yield 'gray', 'median', 'p25', 160, 48, 0
    yield 'gray', 'median', 'odd', 159, 48, 0
    for variant in ('copy', 'inplace', 'inverse', 'default', 'multi', 'offset'):
        yield 'gray', 'binary', variant, 160, 48, 48 if variant in ('copy', 'inplace', 'inverse') else 0
    for w in (7, 159, 319, 320, 321):
        h = 1 if w == 7 else 48
        yield 'gray', 'binary', 'tail', w, h, 0 if w == 7 else h


def label(case):
    fmt, op, variant, w, h, _ = case
    return '%s.%s.%s.%dx%d' % (fmt, op, variant, w, h)


def seed(size, rhs=False, sparse=False):
    # Same byte sequences as the standalone test. Use extra zero pixels for morphology.
    slope, bias = (71, 97) if rhs else (37, 53)
    block = bytes((i * slope + bias) & 255 for i in range(256))
    if sparse:
        block = bytes(v if v >= 128 else 0 for v in block)
    return (block * ((size + 255) // 256))[:size]


FOCUS = ('gray.b_or.tiny.7x1', 'gray.binary.tail.7x1',
         'rgb.b_and.offset.160x48', 'rgb.rsub.offset.160x48')


class Frame:
    def __init__(self, fmt, w, h, data, offset=0, arena=None, slot=0):
        self.fmt = image.GRAYSCALE if fmt == 'gray' else image.RGB565
        n = len(data)
        if arena is None:
            self.owner = bytearray(n + 64)
            start = 16 + ((-uctypes.addressof(self.owner)) & 15) + offset
        else:
            self.owner = arena
            start = ((-uctypes.addressof(arena)) & 32767) + 16 + 16640 * slot + offset
            if n > 16352 or start + n + 16 > len(arena):
                raise ValueError('arena bounds')
        view = memoryview(self.owner)
        self.lo = view[start - 16:start]
        self.buf = view[start:start + n]
        self.hi = view[start + n:start + n + 16]
        self.lo[:] = self.hi[:] = GUARD
        self.buf[:] = data
        self.initial = data
        self.w, self.h = w, h
        self.im = self.wrap()
        if uctypes.addressof(self.buf) & 15 != offset:
            raise ValueError('frame alignment')

    def wrap(self):
        return image.Image(self.w, self.h, self.fmt, buffer=self.buf)

    def check(self, unchanged=False):
        if self.lo != GUARD or self.hi != GUARD:
            raise ValueError('guard')
        if unchanged and self.buf != self.initial:
            raise ValueError('input modified')


def _elf():
    header = bytearray(208)
    esp32.Partition(esp32.Partition.RUNNING).readblocks(0, header)
    if header[32:36] != b'\x32\x54\xcd\xab':
        raise ValueError('application descriptor')
    return binascii.hexlify(header[176:208]).decode()


def _digest(data):
    return binascii.hexlify(hashlib.sha256(data).digest()).decode()


def _stats(values):
    ordered = sorted(values)
    n = len(ordered)
    return [ordered[(n - 1) // 2], ordered[(95 * n - 1) // 100], ordered[-1]]


def _benchmark(case, n, ab, start, budget, invert, arena=None):
    fmt, op, variant, w, h, expected = case
    size = w * h * (1 if fmt == 'gray' else 2)
    initial = b'\x31' * size if variant == 'canny_flat' else seed(size, sparse=variant == 'sparse')
    src = Frame(fmt, w, h, initial, 2 if variant == 'offset' else 0, arena)
    rhs = out = mask = None
    if variant == 'mask':
        mask = Frame('gray', w, h, b'\0\xff' * (w * h // 2))
    result_fmt = src.fmt
    if op.startswith('to_'):
        other = 'rgb' if fmt == 'gray' else 'gray'
        result_fmt = image.RGB565 if other == 'rgb' else image.GRAYSCALE
        if variant == 'copy':
            call = lambda im: getattr(im, op)(copy=True)
        else:
            out = Frame(other, w, h, seed(w * h * (1 if other == 'gray' else 2), True),
                        2 if variant == 'dst2' else 0)
            if variant == 'custom_palette':
                rhs = Frame('rgb', 256, 1, seed(512, True))
                call = lambda im: getattr(im, op)(out=out.im, color_palette=rhs.im)
            elif variant == 'no_palette':
                call = lambda im: getattr(im, op)(out=out.im, color_palette=None)
            else:
                call = lambda im: getattr(im, op)(out=out.im)
    elif op == 'binary':
        ranges = [(32, 166), (191, 217)] if variant == 'multi' else [(32, 166)]
        packed = variant != 'default'
        if packed:
            result_fmt = image.BINARY
        call = lambda im: im.binary(ranges, to_bitmap=packed, copy=variant == 'copy',
                                    invert=variant == 'inverse')
    elif op in ('invert', 'negate'):
        call = lambda im: getattr(im, op)()
    elif op == 'find_edges':
        if variant == 'canny_flat':
            call = lambda im: im.find_edges(image.EDGE_CANNY)
        else:
            call = lambda im: im.find_edges(image.EDGE_SIMPLE, threshold=(0, 200))
    elif op == 'median':
        if mask:
            call = lambda im: im.median(1, mask=mask.im)
        elif variant == 'p25':
            call = lambda im: im.median(1, percentile=0.25)
        else:
            call = lambda im: im.median(1)
    elif op in MORPH:
        if mask:
            call = lambda im: getattr(im, op)(1, threshold=4, mask=mask.im)
        else:
            call = lambda im: getattr(im, op)(1, threshold=4)
    elif variant == 'scalar':
        scalar = 81 if fmt == 'gray' else 0x4210
        call = lambda im: getattr(im, op)(scalar)
    else:
        rhs = Frame(fmt, w, h, seed(size, True), arena=arena, slot=1)
        if mask:
            call = lambda im: getattr(im, op)(rhs.im, mask=mask.im)
        else:
            call = lambda im: getattr(im, op)(rhs.im)
    count = 2 if ab else 1
    times = [[] for _ in range(count)]
    first = [0] * count
    hits = [[1 << 20, -1] for _ in range(count)]
    masks = [[1 << 20, -1] for _ in range(count)]
    dispatch = True
    reference = None
    gc.collect()
    free = gc.mem_free()
    for i in range(-3, n):
        if time.ticks_diff(time.ticks_ms(), start) >= budget:
            raise RuntimeError('benchmark budget')
        for j in range(count):
            arm = (i + j) % count
            src.buf[:] = src.initial
            if out:
                out.buf[:] = out.initial
            # Bitmap compaction changes the image's format. Rewrap before timing.
            arg = src.wrap()
            if ab:
                ab(3 if invert and arm else arm)
            t = time.ticks_us()
            result = call(arg)
            dt = time.ticks_diff(time.ticks_us(), t)
            if ab:
                calls, bits = ab(), ab(2)
                dispatch = dispatch and calls == arm * expected and bits == int(arm and expected > 0)
                for values, value in ((hits[arm], calls), (masks[arm], bits)):
                    values[0] = min(values[0], value)
                    values[1] = max(values[1], value)
            if i == -3:
                first[arm] = dt
            if i >= 0:
                times[arm].append(dt)
            if result.width() != w or result.height() != h or result.format() != result_fmt:
                raise ValueError('shape or format')
            data = result.bytearray()
            if reference is None:
                reference = bytes(data)
            if data != reference:
                raise ValueError('pixel mismatch')
            if out:
                out.check()
                if result is not out.im or out.buf != reference:
                    raise ValueError('output')
            elif variant != 'copy':
                if src.buf[:len(data)] != reference or src.buf[len(data):] != memoryview(src.initial)[len(data):]:
                    raise ValueError('in-place extent')
            src.check(out is not None or variant == 'copy')
            if rhs:
                rhs.check(True)
            if mask:
                mask.check(True)
            result = arg = data = None
    return dict(src=uctypes.addressof(src.buf), rhs=uctypes.addressof(rhs.buf) if rhs else 0,
                name=label(case), expected=expected, us=times, first=first, stats=[_stats(t) for t in times],
                hits=hits if ab else None, masks=masks if ab else None, dispatch=dispatch if ab else None,
                sha=_digest(reference), length=len(reference), exact=True, guard=True, inputs=True, free=free)


def run(n=30, only='', invert=False, budget_ms=110000, with_invert=False, markers=False, fixed=False):
    if n < 1:
        raise ValueError('positive repeats required')
    ab = getattr(image, '_ab', None)
    if fixed and (only or invert or with_invert or markers):
        raise ValueError('fixed layout uses its own case list')
    arena = bytearray(32768 + 2 * 16640) if fixed else None
    start = time.ticks_ms()
    print('S3BEGIN', _elf(), machine.freq(), n, int(ab is not None), int(invert))
    if markers:
        if not ab or only or invert or with_invert:
            raise ValueError('UART replay requires the full diagnostic suite')
        ab(4, -1)
    done = failed = 0
    for case in cases(invert):
        if fixed and label(case) not in FOCUS:
            continue
        if markers:
            ab(4, done * 3)
        if with_invert and case[1] in ('invert', 'negate'):
            case = case[:-1] + (1,)
        if only and only not in label(case):
            continue
        gc.collect()
        try:
            row = _benchmark(case, n, ab, start, budget_ms, invert, arena)
            if ab and not row['dispatch']:
                failed += 1
        except Exception as exc:
            failed += 1
            row = dict(name=label(case), error=repr(exc))
        finally:
            if ab:
                ab(1)
        if markers:
            ab(4, done * 3 + 1)
        print('S3AB', json.dumps(row))
        if markers:
            ab(4, done * 3 + 2)
        done += 1
        row = None
        if time.ticks_diff(time.ticks_ms(), start) >= budget_ms:
            raise RuntimeError('benchmark budget')
    gc.collect()
    print('S3END', done, failed, time.ticks_diff(time.ticks_ms(), start), gc.mem_free())
