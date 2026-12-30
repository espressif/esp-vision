# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Record public image results for comparison between baseline and migrated firmware."""
import gc
import hashlib
import image
import json
import time
import ubinascii


def fixture(fmt):
    obj = image.Image(32, 24, fmt)
    pixels = obj.bytearray()
    for i in range(len(pixels)):
        pixels[i] = (i * 37 + (i // 11) * 13 + 7) & 255
    return obj


def digest(obj):
    return [obj.width(), obj.height(), obj.format(),
            ubinascii.hexlify(hashlib.sha256(obj.bytearray()).digest()).decode()]


class Results:
    def __init__(self):
        self.count = 0

    def __setitem__(self, name, value):
        print('S3_IMAGE_FAMILY_JSON=' + json.dumps({'name': name, 'value': value}))
        self.count += 1


def main():
    result = Results()
    operations = [
        ('clear', (), {}), ('invert', (), {}), ('negate', (), {}),
        ('draw_line', ((2, 3, 27, 19),), {'color': 127, 'thickness': 2}),
        ('draw_rectangle', ((3, 5, 17, 11),), {'color': 99, 'fill': True}),
        ('draw_circle', (16, 12, 7), {'color': 200, 'thickness': 2}),
        ('draw_ellipse', (16, 12, 9, 5, 25), {'color': 150, 'fill': True}),
        ('draw_string', (1, 2, 'Ab7'), {'color': 200, 'scale': 1}),
        ('draw_cross', (10, 11), {'size': 7}),
        ('draw_arrow', (2, 3, 26, 18), {'size': 5}),
        ('draw_edges', ([(3, 3), (25, 4), (22, 20), (4, 18)],), {'fill': True}),
        ('draw_keypoints', ([(10, 10, 30), (23, 15, 90)],), {'size': 7}),
        ('mask_rectangle', (), {}), ('mask_circle', (), {}), ('mask_ellipse', (), {}),
        ('erode', (1,), {}), ('dilate', (1,), {}), ('open', (1,), {}), ('close', (1,), {}),
        ('top_hat', (1,), {}), ('black_hat', (1,), {}),
        ('histeq', (), {}), ('mean', (1,), {}), ('median', (1,), {'percentile': 0.25}),
        ('mode', (1,), {}), ('midpoint', (1,), {'bias': 0.75}),
        ('morph', (1, [1, 0, -1, 2, 0, -2, 1, 0, -1]), {}),
        ('gaussian', (1,), {}), ('blur', (1,), {}), ('gaussian_blur', (1,), {}),
        ('laplacian', (1,), {}), ('bilateral', (1,), {}),
    ]
    for fmt in (image.BINARY, image.GRAYSCALE, image.RGB565):
        for method, args, kwargs in operations:
            print("IMAGE_CASE", fmt, method)
            obj = fixture(fmt)
            format_kwargs = dict(kwargs)
            if fmt == image.BINARY and 'color' in format_kwargs:
                format_kwargs['color'] &= 1
            if fmt == image.BINARY and method == 'histeq':
                # Histogram equalization has no supported GRAY1 backend.
                before = digest(obj)
                try:
                    obj.histeq()
                except NotImplementedError:
                    assert digest(obj) == before
                else:
                    raise AssertionError("binary histeq must explicitly reject this format")
                continue
            returned = getattr(obj, method)(*args, **format_kwargs)
            result[str(fmt) + ':' + method] = [returned is obj, digest(obj)]
            gc.collect()
            time.sleep_ms(20)
        for method in ('b_and', 'b_nand', 'b_or', 'b_nor', 'b_xor', 'b_xnor',
                       'add', 'sub', 'rsub', 'min', 'max', 'difference', 'draw_image', 'blend'):
            print("IMAGE_CASE", fmt, method)
            obj, other = fixture(fmt), fixture(fmt)
            other.invert()
            returned = getattr(obj, method)(other, x=3, y=2, roi=(1, 1, 24, 18), alpha=181)
            result[str(fmt) + ':' + method] = [returned is obj, digest(obj)]
            gc.collect()
            time.sleep_ms(20)
        thresholds = [(30, 180)] if fmt != image.RGB565 else [(10, 80, -90, 90, -90, 90)]
        for invert, zero, copy, bitmap in ((False, False, False, False), (True, True, False, False),
                                           (False, False, True, True)):
            obj = fixture(fmt)
            returned = obj.binary(thresholds, invert=invert, zero=zero, copy=copy, to_bitmap=bitmap)
            result[str(fmt) + ':binary:' + str((invert, zero, copy, bitmap))] = [
                returned is obj, digest(obj), digest(returned)]
            gc.collect()
            time.sleep_ms(20)
        obj = fixture(fmt)
        mask = image.Image(32, 24, image.GRAYSCALE)
        mask.draw_rectangle((3, 4, 20, 15), color=255, fill=True)
        obj.mean(1, threshold=True, offset=7, invert=True, mask=mask)
        result[str(fmt) + ':filter_mask'] = digest(obj)
        for alias in ('get_stats', 'get_statistics', 'statistics'):
            stats = getattr(obj, alias)(bins=17)
            result[str(fmt) + ':' + alias] = list(stats[:])
    obj = fixture(image.GRAYSCALE)
    print("IMAGE_CASE eye")
    result['eye'] = obj.find_eye((2, 2, 24, 18))
    for method in (image.EDGE_SIMPLE, image.EDGE_CANNY):
        obj = fixture(image.GRAYSCALE)
        returned = obj.find_edges(method, threshold=(20, 40))
        result['edges:' + str(method)] = [returned is obj, digest(obj)]
    for method in ('flood_fill', 'gamma_corr', 'lens_corr', 'find_datamatrices'):
        try:
            getattr(obj, method)()
        except Exception as error:
            result['disabled:' + method] = type(error).__name__
        else:
            raise AssertionError('disabled method unexpectedly enabled: ' + method)
    print('S3_IMAGE_FAMILIES_PASS groups=' + str(result.count))


main()
