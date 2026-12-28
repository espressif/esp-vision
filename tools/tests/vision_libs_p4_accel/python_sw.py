# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Append to python_ab.py, then call run('sw', 30) for software controls."""

import image


def software_cases(case, frame):
    gray, rgb = image.GRAYSCALE, image.RGB565
    g = frame(gray, 160, 96)
    r = frame(rgb, 160, 96)
    case('gray.convolve', g, lambda a: a.morph(1, (0, -1, 0, -1, 5, -1, 0, -1, 0)), 0)
    case('gray.get', g, lambda a: a.get_pixel(11, 17), 0, extract=int)
    case('gray.set', g, lambda a: a.set_pixel(11, 17, color=100), 0)
    case('gray.copy', g, lambda a: a.copy(), 0)
    case('gray.bitmap', g, lambda a: a.to_bitmap(copy=True), 0)
    case('scalar.rgb.gray', g, lambda a: image.rgb_to_grayscale((255, 127, 63)), 0, extract=int)
    palette = frame(rgb, 256, 1)
    case('gray.colorize', g, lambda a: a.to_rgb565(out=r.im, color_palette=palette.im), 0,
         (palette,), out=r)
    bayer = frame(image.BAYER, 192, 128)
    case('bayer.rgb', bayer, lambda a: a.to_rgb565(roi=(16, 16, 160, 96), out=r.im), 0, out=r)
    case('rgb.binary', r, lambda a: a.binary([(20, 80, -50, 50, -50, 50)], to_bitmap=True, copy=True), 0)

    for tag, src in (('gray', g), ('rgb', r)):
        case(tag + '.histogram', src, lambda a: a.get_histogram(), 0, extract=repr)
        case(tag + '.statistics', src, lambda a: a.get_statistics(), 0, extract=repr)
        hist = src.im.get_histogram()
        case(tag + '.query.percentile', src, lambda a: hist.get_percentile(.75), 0, extract=repr)
        case(tag + '.query.threshold', src, lambda a: hist.get_threshold(), 0, extract=repr)
        case(tag + '.query.stats', src, lambda a: hist.get_statistics(), 0, extract=repr)

    draws = (
        ('draw_line', (1, 3, 95, 64)), ('draw_circle', (40, 44, 25)),
        ('draw_ellipse', (40, 44, 25, 17, 45)), ('draw_cross', (35, 27)),
        ('draw_arrow', (5, 10, 128, 33)), ('draw_string', (5, 6, 'ESP-VISION')),
        ('draw_keypoints', ([(40, 35, 120), (70, 21, 40)],)),
        ('draw_edges', ([(8, 8), (90, 10), (100, 52), (8, 58)],)),
        ('mask_rectangle', ()), ('mask_ellipse', ()), ('mask_circle', ()),
    )
    for op, args in draws:
        case(op, g, lambda a: getattr(a, op)(*args), 0)

    rect = frame(gray, 160, 120)
    rect.im.clear()
    rect.im.draw_rectangle(12, 12, 40, 40, color=255, fill=True)
    rect.im.draw_circle(111, 69, 21, color=255, thickness=3)
    rect.initial = bytes(rect.buf)
    case('gray.regression', rect, lambda a: a.get_regression([(150, 255)]), 0, extract=repr)
    case('gray.regression.robust', rect, lambda a: a.get_regression(
        [(150, 255)], robust=True, x_stride=4, y_stride=4), 0, extract=repr)
    case('find_blobs', rect, lambda a: a.find_blobs([(150, 255)]), 0, extract=repr)
    case('find_eye', rect, lambda a: a.find_eye((80, 38, 63, 63)), 0)
    for op in ('find_lines', 'find_line_segments', 'find_rects'):
        case(op, rect, lambda a: getattr(a, op)(), 0, extract=repr)
    case('find_circles', rect, lambda a: a.find_circles(r_min=16, r_max=26), 0, extract=repr)

    # Known-answer fixtures from host/device-core/tests/fixtures/device-checks.py.
    tag = frame(gray, 80, 80)
    tag.im.draw_rectangle(0, 0, 80, 80, color=255, fill=True)
    for y in range(6):
        for x in range(6):
            bit = 15 - ((y - 1) * 4 + x - 1)
            white = 0 < x < 5 and 0 < y < 5 and ((0x231b >> bit) & 1)
            tag.im.draw_rectangle((x + 2) * 8, (y + 2) * 8, 8, 8, color=255 if white else 0, fill=True)
    tag.initial = bytes(tag.buf)

    def tag_check(found):
        assert len(found) == 1 and found[0].id == 0 and found[0].hamming == 0, 'AprilTag'
        return found

    case('find_apriltags', tag, lambda a: a.find_apriltags(families=image.TAG16H5, pose=False), 0,
         extract=tag_check)

    def code_check(found):
        assert len(found) == 1 and found[0].payload() == expected, 'payload'
        return found

    bars = '10100011010100111010111101111010001001011001101010100001010000101000010111010010000101100110101'
    barcode = frame(gray, 357, 48)
    active = b'\xff' * 36 + b''.join(b'\x00' * 3 if bit == '1' else b'\xff' * 3 for bit in bars) + b'\xff' * 36
    barcode.initial = b'\xff' * 1428 + active * 40 + b'\xff' * 1428
    expected = '4006381333931'
    case('find_barcodes', barcode, lambda a: a.find_barcodes(), 0, extract=code_check)
    qr = frame(gray, 112, 112)
    qr.im.draw_rectangle(0, 0, 112, 112, color=255, fill=True)
    rows = (
        0x1fc57f, 0x104141, 0x17545d, 0x17415d, 0x174b5d, 0x104e41, 0x1fd57f,
        0x1400, 0x1df5c4, 0x72e6f, 0xb6a2d, 0x19798, 0x10ea6c, 0x14a7,
        0x1fd5fc, 0x1054a3, 0x175573, 0x174a9a, 0x175a6d, 0x105b93, 0x1fd271,
    )
    for y, bits in enumerate(rows):
        for x in range(21):
            if (bits >> (20 - x)) & 1:
                qr.im.draw_rectangle(14 + x * 4, 14 + y * 4, 4, 4, color=0, fill=True)
    qr.initial = bytes(qr.buf)
    expected = 'ESP-VISION S2'
    case('find_qrcodes', qr, lambda a: a.find_qrcodes(), 0, extract=code_check)

    # Keep these software controls on partial MCUs. python_decode.py covers hardware.
    r = frame(rgb, 158, 94)
    encoded = r.im.to_jpeg(quality=75, copy=True)
    case('jpeg.decode.rgb', r, lambda a: encoded.to_rgb565(copy=True), 0)
    case('jpeg.decode.gray', r, lambda a: encoded.to_grayscale(copy=True), 0)
    case('jpeg.transcode', r, lambda a: encoded.to_jpeg(
        x_scale=.5, y_scale=.5, quality=40, copy=True), 0)
