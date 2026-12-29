# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Run run_save(path) with an unused .jpg path on a writable volume."""

import image
import os


def run_save(path):
    assert path.lower().endswith(('.jpg', '.jpeg'))
    try:
        os.stat(path)
    except OSError as exc:
        if exc.args[0] != 2:
            raise
    else:
        raise ValueError('refusing existing file')

    try:
        # A dark border surrounds four distinct quadrants. A top-left crop
        # of the correct size must still fail the content checks.
        for fmt in (image.GRAYSCALE, image.RGB565):
            step = 1 if fmt == image.GRAYSCALE else 2
            data = bytearray(240 * 320 * step)
            for i, gray in enumerate((48, 104, 160, 224)):
                x = 16 + (i % 2) * 80
                y = 16 + (i // 2) * 80
                pixel = bytes((gray,))
                if step == 2:
                    color = (gray >> 3) * 2049 + (gray >> 2) * 32
                    pixel = bytes((color & 255, color >> 8))
                for j in range(y, y + 80):
                    at = (240 * j + x) * step
                    data[at:at + 80 * step] = pixel * 80
            src = image.Image(240, 320, fmt, buffer=data)
            jpg = src.to_jpeg(quality=85, copy=True)
            for obj in (src, jpg):
                before = bytes(obj.bytearray())
                obj.save(path, roi=(16, 16, 160, 160), quality=85)
                saved = image.Image(path)
                assert (saved.width(), saved.height()) == (160, 160)
                pixels = saved.to_grayscale(copy=True).bytearray()
                for i, expected in enumerate((48, 104, 160, 224)):
                    for offset in (8, 71):
                        x = (i % 2) * 80 + offset
                        y = (i // 2) * 80 + offset
                        assert abs(pixels[160 * y + x] - expected) < 20, (fmt, i, offset)
                obj.save(path, roi=(211, 301, 60, 60))
                edge = image.Image(path)
                assert (edge.width(), edge.height()) == (29, 19)
                assert bytes(obj.bytearray()) == before
            for roi in (None, (0, 0, 240, 320)):
                if roi is None:
                    jpg.save(path)
                else:
                    jpg.save(path, roi=roi)
                with open(path, 'rb') as file:
                    assert file.read() == bytes(jpg.bytearray())
            print('SAVE_ROI_PASS', fmt)
    finally:
        try:
            os.remove(path)
        except OSError as exc:
            if exc.args[0] != 2:
                raise
