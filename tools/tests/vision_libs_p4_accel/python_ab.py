# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""P4 diagnostic firmware only. Append run('all', 30), or use a named group.

image._ab(0/1) resets instrumentation and selects C/candidate. _ab() reads
completed calls, _ab(2) reads their bitmask. Only 'file' and 'io' use files.
Times are microseconds. Heap readings are GC heap deltas, not peak usage.
"""

import binascii
import gc
import hashlib
import image
import json
import machine
import math
import os
import time
import uctypes

G = image.GRAYSCALE
R = image.RGB565
PIE = 1
PPA = 2
JPEG = 4
INDEXED = 8
GUARD = b'\xa5' * 16


def digest(data):
    return binascii.hexlify(hashlib.sha256(data).digest()).decode()


class Frame:
    def __init__(self, fmt, w=160, h=48, seed=37, offset=0):
        self.fmt, self.w, self.h = fmt, w, h
        n = w * h * (1 if fmt == G else 2)
        self.owner = bytearray(n + 288)
        i = 16 + ((-uctypes.addressof(self.owner) - 16) & 127) + offset
        m = memoryview(self.owner)
        self.lo, self.buf, self.hi = m[i - 16:i], m[i:i + n], m[i + n:i + n + 16]
        self.lo[:] = self.hi[:] = GUARD
        assert (uctypes.addressof(self.buf) & 127) == offset
        block = bytes(((j * seed) ^ (j >> 2) ^ (j // w * 23)) & 255 for j in range(min(n, 2039)))
        self.initial = (block * ((n + len(block) - 1) // len(block)))[:n]
        self.buf[:] = self.initial

    def wrap(self):
        return image.Image(self.w, self.h, self.fmt, buffer=self.buf)

    def guard(self):
        assert bytes(self.lo) == GUARD and bytes(self.hi) == GUARD, 'guard'


def rgb_chart(frame):
    # Match variant 0 of the native RGB565 chart in main.c.
    w, h = frame.w, frame.h
    for y in range(h):
        for x in range(w):
            tile = ((x // 23 + y // 17) & 1) * 6
            r = x * 25 // w + tile
            g = y * 50 // h + tile * 2
            b = (x + y) * 24 // (w + h)
            p = (r << 11) | (g << 5) | b
            i = (y * w + x) * 2
            frame.buf[i] = p & 255
            frame.buf[i + 1] = p >> 8
    frame.initial = bytes(frame.buf)
    return frame


def check_jpeg(data, src, sampling):
    assert data[:2] == b'\xff\xd8' and data[-2:] == b'\xff\xd9', 'SOI/EOI'
    i = 2
    while data[i:i + 2] != b'\xff\xc0':
        assert data[i] == 255 and data[i + 1] != 218, 'no SOF0'
        i += 2 + data[i + 2] * 256 + data[i + 3]
    assert data[i + 5] * 256 + data[i + 6] == src.h
    assert data[i + 7] * 256 + data[i + 8] == src.w
    assert data[i + 9] == (1 if src.fmt == G else 3), 'channels'
    assert data[i + 11] == sampling, 'sampling'
    encoded = image.Image(src.w, src.h, image.JPEG, buffer=data)
    # Both encoders must be scored with the same decoder. The timed
    # operation's counters have already been captured by case().
    image._ab(0)
    out = encoded.to_grayscale(copy=True) if src.fmt == G else encoded.to_rgb565(copy=True)
    pixels = out.bytearray()
    error = 0
    # Deterministic subsample of the decoded image, outside the timed call.
    for k in range(512):
        ix = (k * 137) % (src.w * src.h)
        if src.fmt == G:
            d = src.initial[ix] - pixels[ix]
            error += d * d
        else:
            ix *= 2
            a = src.initial[ix] + 256 * src.initial[ix + 1]
            b = pixels[ix] + 256 * pixels[ix + 1]
            for shift, mask, step in ((11, 31, 8), (5, 63, 4), (0, 31, 8)):
                d = (((a >> shift) & mask) - ((b >> shift) & mask)) * step
                error += d * d
    count = 512 if src.fmt == G else 1536
    return [len(data), digest(pixels), 10 * math.log10(65025 * count / max(1, error))]


def run(group='all', n=30, only='', path=None, raw=True):
    groups = ('point', 'filters', 'geo', 'draw', 'jpeg', 'other')
    assert group in groups + ('all', 'file', 'sw', 'io', 'extra', 'orient', 'edges') and n >= 1
    print('PYBEGIN', group, machine.freq(), n, only)
    totals = [0, 0]

    def case(name, src, fn, expect, others=(), sampling=0, out=None, extract=None, reference=None):
        if only and only not in name:
            return
        gc.collect()
        obj = dict(op=name, w=src.w, h=src.h, expected=expect, n=n)
        try:
            samples = [[], []]
            signatures = [None, None]
            metrics = [None, None]
            hits = [[], []]
            masks = [[], []]
            delta = [[], []]
            first = [0, 0]
            before = gc.mem_free()
            for i in range(-3, n):
                for arm in ((1, 0) if i % 2 else (0, 1)):
                    src.buf[:] = src.initial
                    if out:
                        out.buf[:] = out.initial
                    arg = src.wrap()
                    if name == 'flush.mux':
                        # Drain lossy preview slots outside timing, including USJ pacing.
                        time.sleep_ms(130)
                    image._ab(arm)
                    free = gc.mem_free()
                    t = time.ticks_us()
                    result = fn(arg)
                    elapsed = time.ticks_diff(time.ticks_us(), t)
                    used = free - gc.mem_free()
                    calls, mask = image._ab(), image._ab(2)
                    if i == -3:
                        first[arm] = elapsed
                    if i >= 0:
                        samples[arm].append(elapsed)
                        delta[arm].append(used)
                        hits[arm].append(calls)
                        masks[arm].append(mask)
                    src.guard()
                    if out:
                        out.guard()
                        assert result is out.im and bytes(src.buf) == src.initial, 'out source'
                    if group in ('file', 'io') and name.startswith('save.'):
                        with open(path, 'rb') as f:
                            data = f.read()
                        if extract:
                            assert data == extract(result), 'JPEG bytes changed'
                    elif group == 'io':
                        data = result.bytearray()
                        assert result.width() == src.w and result.height() == src.h, 'decoded shape'
                        assert bytes(data) == src.initial, 'round trip'
                    elif extract:
                        data = repr(extract(result)).encode()
                    elif isinstance(result, tuple):
                        data = str(result).encode()
                    else:
                        assert result is not None, 'missing output'
                        data = result.bytearray()
                    sig = digest(data)
                    if not sampling and not extract and not isinstance(result, tuple):
                        sig += '/%d/%d/%d' % (result.width(), result.height(), result.format())
                    if signatures[arm] is None:
                        signatures[arm] = sig
                        if sampling:
                            metrics[arm] = check_jpeg(data, reference or src, sampling)
                    assert sig == signatures[arm], 'unstable output'
                    result = data = arg = None

            for frame in others:
                frame.guard()
                assert bytes(frame.buf) == frame.initial, 'operand mutated'
            obj['sha'] = signatures
            obj['first'] = first
            obj['p50'] = [sorted(v)[(n - 1) // 2] for v in samples]
            obj['p95'] = [sorted(v)[(95 * n - 1) // 100] for v in samples]
            obj['hits'] = [[min(v), max(v)] for v in hits]
            obj['masks'] = [[min(v), max(v)] for v in masks]
            obj['gc_delta'] = [sorted(v)[(n - 1) // 2] for v in delta]
            obj['gc_free_start'] = before
            if raw:
                obj['us'] = samples
            exact = signatures[0] == signatures[1]
            obj['exact'] = exact
            if sampling:
                obj['jpeg_bytes_decoded_sha_sample_psnr'] = metrics
            obj['dispatch'] = (max(hits[0]) == max(masks[0]) == 0 and
                               (min(hits[1]) > 0 if expect else max(hits[1]) == 0) and
                               min(masks[1]) == max(masks[1]) == expect)
            # Lossy JPEG has a distinct quality gate, never infer pixel identity.
            obj['status'] = 'review' if sampling and expect else 'pass' if exact else 'mismatch'
            if not obj['dispatch']:
                obj['status'] = 'dispatch' if exact or sampling else 'dispatch+mismatch'
        except Exception as exc:
            obj['status'] = 'error'
            obj['error'] = repr(exc)
        finally:
            image._ab(1)
        totals[0] += 1
        totals[1] += obj['status'] not in ('pass', 'review')
        print('PYAB', json.dumps(obj))

    def frame(*args):
        f = Frame(*args)
        f.im = f.wrap()
        return f

    if group in ('point', 'all'):
        for fmt, tag in ((G, 'gray'), (R, 'rgb')):
            src = frame(fmt)
            rhs = frame(fmt, 160, 48, 53)
            for op in ('b_and', 'b_nand', 'b_or', 'b_nor', 'b_xor', 'b_xnor',
                       'add', 'sub', 'rsub', 'min', 'max', 'difference'):
                case(tag + '.' + op, src, lambda a: getattr(a, op)(rhs.im), PIE, (rhs,))
                if fmt == G or not op.startswith('b_'):
                    value = 81 if fmt == G else 0x4210
                    case(tag + '.' + op + '.scalar', src, lambda a: getattr(a, op)(value), PIE)
        case('rgb.add.offset', frame(R, 160, 48, 37, 2), lambda a: a.add(rhs.im), 0, (rhs,))
        case('rgb.add.scalar.short', frame(R, 32, 1), lambda a: a.add(0x4210), 0)
        g = frame(G)
        for separate in (True, False):
            case('gray.binary.' + ('out' if separate else 'inplace'), g,
                 lambda a: a.binary([(60, 171)], to_bitmap=True, copy=separate), PIE)
        case('gray.binary.default', g, lambda a: a.binary([(60, 171)]), PIE)
        case('gray.binary.inverse', g, lambda a: a.binary([(60, 171)], invert=True, copy=True), PIE)
        case('gray.binary.zero', g, lambda a: a.binary([(60, 171)], zero=True), 0)
        mask = frame(G, 160, 48, 71)
        case('gray.binary.mask', g, lambda a: a.binary([(60, 171)], mask=mask.im), 0, (mask,))
        case('gray.binary.ranges', g, lambda a: a.binary([(7, 19), (80, 99)]), 0)
        case('gray.binary.multi', g, lambda a: a.binary([(7, 19), (80, 99)], to_bitmap=True, copy=True), 0)

    if group in ('filters', 'all'):
        g = frame(G)
        case('median', g, lambda a: a.median(1), PIE)
        case('median.p25', g, lambda a: a.median(1, percentile=0.25), PIE)
        case('median.offset', frame(G, 160, 48, 37, 2), lambda a: a.median(1), 0)
        case('gaussian', g, lambda a: a.gaussian(1), PIE)
        case('gaussian.odd', frame(G, 159, 48), lambda a: a.gaussian(1), 0)
        case('canny', g, lambda a: a.find_edges(image.EDGE_CANNY), PIE)
        case('simple', g, lambda a: a.find_edges(image.EDGE_SIMPLE), PIE)
        for fmt, tag in ((G, 'gray'), (R, 'rgb')):
            src = frame(fmt)
            for op in ('erode', 'dilate', 'open', 'close', 'top_hat', 'black_hat'):
                case(tag + '.' + op, src, lambda a: getattr(a, op)(1, threshold=3), PIE)

    if group in ('geo', 'all'):
        g, r, y = frame(G), frame(R), frame(image.YUV422)
        case('gray.rgb', g, lambda a: a.to_rgb565(out=r.im), PIE, out=r)
        case('rgb.gray', r, lambda a: a.to_grayscale(out=g.im), PIE, out=g)
        case('yuv.gray', y, lambda a: a.to_grayscale(copy=True), PIE)
        case('yuv.rgb', y, lambda a: a.to_rgb565(copy=True), PIE)
        case('gray.area', g, lambda a: a.scale(x_scale=.5, y_scale=.5, hint=image.AREA, copy=True), PIE)
        case('rgb.nearest', r, lambda a: a.scale(x_scale=.5, y_scale=.5, copy=True), 0)
        case('gray.bilinear', g, lambda a: a.scale(x_scale=.75, y_scale=.75, hint=image.BILINEAR, copy=True), 0)
        case('gray.bicubic', g, lambda a: a.scale(x_scale=.75, y_scale=.75, hint=image.BICUBIC, copy=True), 0)
        for fmt, tag in ((G, 'gray'), (R, 'rgb')):
            src, dst = frame(fmt, 352, 256), frame(fmt, 320, 240, 11)
            case(tag + '.crop', src, lambda a: a.crop(roi=(16, 8, 320, 240), out=dst.im),
                 PPA if fmt == R else 0, out=dst)

    if group == 'orient':
        for fmt, tag in ((G, 'gray'), (R, 'rgb')):
            src = frame(fmt, 320, 240)
            for bits in range(1, 8):
                hint = ((image.HMIRROR if bits & 1 else 0) | (image.VFLIP if bits & 2 else 0)
                        | (image.TRANSPOSE if bits & 4 else 0))
                w, h = (240, 320) if bits & 4 else (320, 240)
                dst = frame(fmt, w, h, 11)
                case(tag + '.srm.%d' % bits, src, lambda a: a.copy(hint=hint, out=dst.im),
                     PPA if fmt == R or bits & 5 else 0, out=dst)
            dst = frame(fmt, 320, 240, 11, 2)
            case(tag + '.srm.offset', src, lambda a: a.copy(hint=image.HMIRROR, out=dst.im), 0, out=dst)

            def overlapping(a):
                try:
                    a.copy(hint=image.HMIRROR, out=a)
                except ValueError as exc:
                    assert 'overlap' in str(exc)
                    assert bytes(a.bytearray()) == src.initial
                    return True
                raise AssertionError('accepted overlap')

            case(tag + '.srm.overlap', src, overlapping, 0, extract=bool)

    if group == 'edges':
        for w in (7, 159, 160, 319, 320, 321):
            g = frame(G, w, 1 if w == 7 else 48)
            case('gray.tail.%d' % w, g, lambda a: a.binary([(0, 127)]), PIE if w >= 64 else 0)
        src = frame(G, 320, 240)
        case('gray.area.large', src, lambda a: a.scale(x_scale=.5, y_scale=.5, hint=image.AREA, copy=True), PIE)
        idx, col, alp = frame(G, 160, 160), frame(R, 256, 1, 53), frame(G, 256, 1, 67)
        for op in ('assign', 'replace', 'set', 'blend'):
            case('indexed.' + op, frame(R, 160, 160), lambda a: getattr(a, op)(
                idx.im, color_palette=col.im, alpha_palette=alp.im), INDEXED, (idx, col, alp))

    if group in ('draw', 'all'):
        for fmt, tag in ((G, 'gray'), (R, 'rgb')):
            src = frame(fmt, 320, 240)
            rhs = frame(fmt, 320, 240, 53)
            alpha = 127 if fmt == G else 255
            case(tag + '.draw', src, lambda a: a.draw_image(rhs.im, alpha=alpha), PIE, (rhs,))
            case(tag + '.fill', src, lambda a: a.draw_rectangle(0, 0, 320, 240, color=117, fill=True), PIE)
            case(tag + '.fill.small', src, lambda a: a.draw_rectangle(0, 0, 160, 48, color=117, fill=True), PIE)
            case(tag + '.clear', src, lambda a: a.clear(), 0)
        idx, col, alp = frame(G, 320, 320), frame(R, 256, 1, 53), frame(G, 256, 1, 67)
        for w in (320, 480):
            scale = w / 320
            case('indexed.%d' % w, frame(R, w, w), lambda a: a.draw_image(
                idx.im, x_scale=scale, y_scale=scale, color_palette=col.im, alpha_palette=alp.im),
                INDEXED, (idx, col, alp))

    if group in ('jpeg', 'all'):
        r = rgb_chart(frame(R, 240, 320))
        for mode, tag, expect, sample in ((image.JPEG_SUBSAMPLING_420, '420', JPEG, 34),
                                          (image.JPEG_SUBSAMPLING_422, '422', JPEG, 33),
                                          (image.JPEG_SUBSAMPLING_444, '444', 0, 17)):
            case('jpeg.' + tag, r, lambda a: a.to_jpeg(quality=40, subsampling=mode, copy=True),
                 expect, sampling=sample)
        case('jpeg.default', r, lambda a: a.to_jpeg(), 0, sampling=17)
        case('jpeg.compress', r, lambda a: a.compress(quality=40), JPEG, sampling=33)
        case('jpeg.gray', frame(G, 240, 320), lambda a: a.to_jpeg(quality=40, copy=True), JPEG, sampling=17)
        case('jpeg.odd', frame(R, 239, 319), lambda a: a.to_jpeg(quality=40, copy=True), 0, sampling=33)
        case('jpeg.offset', frame(R, 240, 320, 37, 2), lambda a: a.to_jpeg(quality=40, copy=True), 0, sampling=33)

    if group in ('other', 'all'):
        src = frame(G)
        for width in (16, 32, 17):
            patch = src.im.copy(roi=(32, 8, width, 16))
            case('template.%d' % width, src, lambda a: a.find_template(
                patch, .5, step=2, search=image.SEARCH_EX), PIE if width % 16 == 0 else 0)
        for op in ('mean', 'mode', 'midpoint', 'laplacian', 'bilateral'):
            case('gray.' + op, src, lambda a: getattr(a, op)(1), 0)
        case('gray.histeq', src, lambda a: a.histeq(), 0)
        case('gray.invert', src, lambda a: a.invert(), 0)
        case('gray.hist', src, lambda a: tuple(a.get_histogram().bins()), 0)
        case('gray.stats', src, lambda a: tuple(a.get_statistics()[0:8]), 0)

    if group == 'extra':
        extra_cases(case, frame)

    if group == 'sw':
        software_cases(case, frame)

    if group in ('file', 'io'):
        assert path and path[-4:] in (('.jpg',) if group == 'file' else ('.bmp', '.ppm', '.pgm'))
        try:
            os.stat(path)
        except OSError as exc:
            if exc.args[0] != 2:
                raise
        else:
            raise ValueError('refusing existing file')
        try:
            if group == 'io':
                ext = path[-3:]
                src = frame(G if ext == 'pgm' else R, 80, 64)
                src.im.save(path)
                # Saving renders into a temporary image first. The 160-byte
                # RGB565 rows use PIE. The BMP/PNM codecs themselves use C.
                case('save.' + ext, src, lambda a: a.save(path), PIE if src.fmt == R else 0)
                case('load.' + ext, src, lambda a: image.Image(path), 0)
            else:
                r = rgb_chart(frame(R, 240, 320))
                case('save.full', r, lambda a: a.save(path, quality=40), JPEG, sampling=33)
                crop = frame(R, 160, 160)
                crop.initial = b''.join(r.initial[2 * (y * r.w + 16):2 * (y * r.w + 176)] for y in range(16, 176))
                case('save.roi', r, lambda a: a.save(path, quality=40, roi=(16, 16, 160, 160)),
                     0, sampling=33, reference=crop)
                encoded = r.im.to_jpeg(quality=40, copy=True)
                saved = bytes(encoded.bytearray())
                case('save.passthrough', r, lambda a: encoded.save(path), 0,
                     sampling=33, extract=lambda result: saved)
                encoded.save(path)
                case('load.jpg', r, lambda a: image.Image(path), 0, extract=lambda result: bytes(result.bytearray()))
        finally:
            try:
                os.remove(path)
            except OSError as exc:
                if exc.args[0] != 2:
                    raise

    gc.collect()
    print('PYEND', totals, gc.mem_free())


def soak(n=1000):
    """Repeat the same aligned grayscale inputs, with no preview transport."""
    src = Frame(G, 160, 48)
    im = src.wrap()

    def exercise(jpeg, count):
        last = None
        hits = 0
        for i in range(count):
            src.buf[:] = src.initial
            image._ab(1)
            out = im.to_jpeg(quality=40, copy=True) if jpeg else im.binary([(40, 150)])
            assert image._ab(2) == (JPEG if jpeg else PIE), 'unexpected fallback'
            hits += image._ab()
            if i == 0 or i == count - 1:
                src.guard()
                sig = digest(out.bytearray())
                assert last is None or sig == last, 'unstable output'
                last = sig
        return hits

    for jpeg in (False, True):
        exercise(jpeg, 5)
        gc.collect()
        before = gc.mem_free()
        hits = exercise(jpeg, n)
        gc.collect()
        print('PYSOAK', 'jpeg' if jpeg else 'binary', n, hits, before, gc.mem_free())
