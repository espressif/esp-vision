# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Host-only integer reference for S3 MicroPython output bytes."""

from functools import lru_cache
import hashlib
import struct

from device import LOGIC, MATH, MORPH, seed


def channel(op, a, b, limit):
    if op == 'add':
        return min(a + b, limit)
    if op == 'sub':
        return max(0, a - b)
    if op == 'rsub':
        return max(0, b - a)
    if op == 'min':
        return min(a, b)
    if op == 'max':
        return max(a, b)
    if op == 'difference':
        return abs(a - b)
    raise ValueError(op)


def combine(op, a, b, rgb):
    if op in LOGIC:
        base = {'nand': 'and', 'nor': 'or', 'xnor': 'xor'}.get(op, op)
        result = {'and': a & b, 'or': a | b, 'xor': a ^ b}[base]
        return result if base == op else result ^ (65535 if rgb else 255)
    if not rgb:
        return channel(op, a, b, 255)
    return sum(channel(op, a >> shift & mask, b >> shift & mask, mask) << shift
               for shift, mask in ((11, 31), (5, 63), (0, 31)))


def luma(pixel):
    r, g, b = pixel >> 11, pixel >> 5 & 63, pixel & 31
    return (38 * (r << 3 | r >> 2) + 75 * (g << 2 | g >> 4) + 15 * (b << 3 | b >> 2)) >> 7


def threshold(src, w, h, variant):
    selected = [((32 <= p <= 166 or (variant == 'multi' and 191 <= p <= 217))
                 != (variant == 'inverse')) for p in src]
    if variant == 'default':
        return bytes(255 * flag for flag in selected)
    stride = ((w + 31) // 32) * 4
    # In-place writes must preserve padding bits and padding bytes of each row.
    result = bytearray(src[:stride * h])
    for i, flag in enumerate(selected):
        y, x = divmod(i, w)
        pos, bit = y * stride + x // 8, 1 << (x % 8)
        result[pos] = (result[pos] & ~bit) | (bit if flag else 0)
    return bytes(result)


def neighborhood(src, w, h, op, variant, rgb):
    def stage(values, method, cutoff=4):
        output = []
        for i, pixel in enumerate(values):
            if variant == 'mask' and i % 2 == 0:
                output.append(pixel)
                continue
            y, x = divmod(i, w)
            taps = [values[row * w + col]
                    for row in (max(y - 1, 0), y, min(y + 1, h - 1))
                    for col in (max(x - 1, 0), x, min(x + 1, w - 1))]
            if method == 'median':
                # This API uses the fourth of nine values and six-bit quantization.
                value = sorted(taps)[1 if variant == 'p25' else 3] & 252
            elif method == 'highpass':
                value = 255 if 9 * pixel - sum(taps) <= 200 else 0
            elif method == 'erode':
                value = 0 if taps.count(0) > cutoff else pixel
            else:
                value = (65535 if rgb else 255) if 9 - taps.count(0) > cutoff else pixel
            output.append(value)
        return output

    if op == 'find_edges':
        if variant == 'canny_flat':
            return [0] * (w * h)
        return stage(stage(src, 'highpass'), 'erode', 2)
    if op in ('median', 'erode', 'dilate'):
        return stage(src, op)
    first, second = (('erode', 'dilate') if op in ('open', 'top_hat') else ('dilate', 'erode'))
    result = stage(stage(src, first), second)
    if op in ('top_hat', 'black_hat'):
        result = [p if variant == 'mask' and i % 2 == 0 else combine('difference', p, result[i], rgb)
                  for i, p in enumerate(src)]
    return result


def pixels(case):
    fmt, op, variant, w, h, _ = case
    rgb = fmt == 'rgb'
    n = w * h
    size = n * (2 if rgb else 1)
    src = seed(size, sparse=variant == 'sparse')
    if variant == 'canny_flat':
        src = b'\x31' * size
    if op == 'binary':
        return threshold(src, w, h, variant)
    if op in ('negate', 'invert'):
        return bytes(p ^ 255 for p in src)
    data = struct.unpack('<%dH' % n, src) if rgb else src
    op = op.removeprefix('b_')
    if op == 'to_grayscale':
        return bytes(map(luma, data))
    if variant == 'custom_palette':
        palette = struct.unpack('<256H', seed(512, True))
        return struct.pack('<%dH' % n, *(palette[p] for p in data))
    if op == 'to_rgb565' or variant == 'no_palette':
        return struct.pack('<%dH' % n, *((v >> 3) << 11 | (v >> 2) << 5 | (v >> 3) for v in data))
    if op in MATH + LOGIC:
        rhs = seed(size, True)
        other = struct.unpack('<%dH' % n, rhs) if rgb else rhs
        if variant == 'scalar':
            other = [0x4210 if rgb else 81] * n
        result = [a if variant == 'mask' and i % 2 == 0 else combine(op, a, other[i], rgb)
                  for i, a in enumerate(data)]
    elif op in MORPH + ('median', 'find_edges'):
        result = neighborhood(data, w, h, op, variant, rgb)
    else:
        raise ValueError(case)
    return struct.pack('<%dH' % n, *result) if rgb else bytes(result)


@lru_cache(maxsize=None)
def signature(case):
    data = pixels(case)
    return hashlib.sha256(data).hexdigest(), len(data)
