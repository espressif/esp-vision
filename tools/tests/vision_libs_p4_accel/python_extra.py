# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Additional method-index checks for run('extra', 30), connected EV-MUX client."""

import image


def extra_cases(case, frame):
    g = frame(image.GRAYSCALE)
    rhs = frame(image.GRAYSCALE, 160, 48, 53)
    r = frame(image.RGB565)
    pie = 1
    for op in ('and', 'nand', 'or', 'nor', 'xor', 'xnor'):
        case('alias.' + op, g, lambda a: getattr(a, op)(rhs.im), pie, (rhs,))
        case('rgb.b_' + op + '.scalar', r, lambda a: getattr(a, 'b_' + op)(0x4210), 0)
    for op in ('assign', 'replace', 'set', 'blend'):
        case('alias.' + op, g, lambda a: getattr(a, op)(rhs.im, alpha=127), pie, (rhs,))
    for op in ('blur', 'gaussian_blur'):
        case('alias.' + op, g, lambda a: getattr(a, op)(1), pie)
    case('alias.negate', g, lambda a: a.negate(), 0)
    hist = g.im.get_histogram()
    for op in ('get_stats', 'statistics'):
        case('alias.hist.' + op, g, lambda a: getattr(hist, op)(), 0, extract=repr)
        case('alias.' + op, g, lambda a: getattr(a, op)(), 0, extract=repr)
    for op in ('get_hist', 'histogram'):
        case('alias.' + op, g, lambda a: getattr(a, op)(), 0, extract=repr)

    def disabled_palette(a):
        try:
            getattr(a, op)(copy=True)
        except ValueError as exc:
            assert 'pre-defined color palettes are not enabled' in str(exc), 'unexpected palette error'
            return True
        raise AssertionError('unexpected built-in palette')

    for op in ('to_rainbow', 'to_ironbow'):
        case(op, g, disabled_palette, 0, extract=bool)
    colors = (('binary', 1), ('grayscale', 87), ('rgb', (62, 83, 194)),
              ('lab', (55, 22, -19)), ('yuv', (14, -24, 40)))
    for src, value in colors:
        for dst, unused in colors:
            if src == dst or (src == 'rgb' and dst == 'grayscale'):
                continue  # scalar.rgb.gray is in python_sw.py
            op = src + '_to_' + dst
            case('color.' + op, g, lambda a: getattr(image, op)(value), 0, extract=repr)

    case('rgb.mean', r, lambda a: a.mean(1), 0)
    case('gray.clear.mask', g, lambda a: a.clear(mask=rhs.im), 0, (rhs,))
    case('gray.outline', g, lambda a: a.draw_rectangle(5, 5, 90, 32), 0)
    case('draw_edges.markers', g, lambda a: a.draw_edges(
        [(7, 7), (90, 8), (99, 31), (8, 36)], size=3), 0)

    def disabled_png(a):
        try:
            a.to_png(copy=True)
        except RuntimeError as exc:
            assert 'PNG encoder is not enabled' in str(exc), 'unexpected PNG error'
            return True
        raise AssertionError('unexpected PNG encoder')

    def mux_flush(a):
        assert a.flush() is None, 'flush result'
        return a

    case('png.disabled', g, disabled_png, 0, extract=bool)
    # The connected EV-MUX session requests a frame. This checks submission, not receipt.
    case('flush.mux', g, mux_flush, 4)
