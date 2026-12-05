# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Compare fractional AREA with an independent fixed-point scalar oracle."""
import struct
import subprocess
import unittest
import random
from tools.tests import test_esp_vision_libs_s2 as s2


def f32(value):
    return struct.unpack("f", struct.pack("f", value))[0]


def axis(q, step, length, unit, binary):
    shift = 8 if unit == 256 else 10
    start = q >> 16
    end = start + ((step + 65535) >> 16) - 1
    total = unit + ((step >> shift) & (unit - 1))
    first = unit - (((q + unit - 1) >> shift) & (unit - 1))
    last = ((q + step + unit - 1) >> shift) & (unit - 1)
    if last == 0 and first < total:
        last = unit
    if end >= length:
        end = length - 1
        last = 0 if end == start else unit
    if first + last < (unit if binary else total):
        first += unit // 2
        last += unit // 2
    if first + last > total:
        last -= 1
    assert 0 <= start <= end < length and first >= 0 and last >= 0
    return start, end, first, last


def area_pixel(image, x, y, fx, fy, unit, binary):
    if not (fx & 0xffff) and not (fy & 0xffff):
        x0, y0 = (x * fx) >> 16, (y * fy) >> 16
        x1 = min(len(image[0]), x0 + (fx >> 16))
        y1 = min(len(image), y0 + (fy >> 16))
        count = (x1 - x0) * (y1 - y0)
        return (sum(image[yy][xx] for yy in range(y0, y1) for xx in range(x0, x1)) + count // 2) // count
    x0, x1, left, right = axis(x * fx, fx, len(image[0]), unit, binary)
    y0, y1, top, bottom = axis(y * fy, fy, len(image), unit, binary)
    nx, ny = max(0, x1 - x0 - 1), max(0, y1 - y0 - 1)
    area = (top + bottom) * (left + right)
    acc = (image[y0][x0] * top * left + image[y0][x1] * top * right +
           image[y1][x0] * bottom * left + image[y1][x1] * bottom * right)
    shift = 8 if unit == 256 else 6
    bias = 128 if unit == 256 else 63
    area, acc = (area + unit - 1) >> shift, (acc + bias) >> shift
    area += nx * (top + bottom) + ny * (left + right)
    for i in range(x0 + 1, x1):
        acc += image[y0][i] * top + image[y1][i] * bottom
    for i in range(y0 + 1, y1):
        acc += image[i][x0] * left + image[i][x1] * right
    area, acc = (area + unit - 1) >> shift, (acc + bias) >> shift
    area += nx * ny
    for yy in range(y0 + 1, y1):
        for xx in range(x0 + 1, x1):
            acc += image[yy][xx]
    assert area > 0
    return (acc + area // 2) // area


class FractionalAreaReferenceTests(s2.EspVisionLibsImageTests):
    def test_fractional_area_scalar_reference(self):
        binary = self.build / "area-reference"
        self.command([self.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                      *self.definitions, *self.includes, str(s2.FIXTURES / "area_reference_driver.c"),
                      *map(str, self.objects), "-pthread", "-Wl,--gc-sections", "-lm", "-o", str(binary)])
        dimensions = [(3, 3, 2, 2), (4, 4, 3, 3), (5, 6, 3, 4), (7, 5, 3, 2), (3, 6, 7, 4)]
        rng = random.Random(20261121)
        while len(dimensions) < 25:
            width, height = rng.randint(2, 11), rng.randint(2, 11)
            dw, dh = rng.randint(1, 11), rng.randint(1, 11)
            candidate = (width, height, dw, dh)
            if (dw < width or dh < height) and candidate not in dimensions:
                dimensions.append(candidate)
        for width, height, dw, dh in dimensions:
            fx = int(f32(65536.0 / f32(dw / width)))
            fy = int(f32(65536.0 / f32(dh / height)))
            for fmt in (0, 1, 2):
                for seed in range(4):
                    rows, wire = [], bytearray()
                    for y in range(height + 2):
                        row = []
                        for x in range(width + 2):
                            if fmt == 0:
                                pixel = (x * y + x + y + seed) & 1
                            elif fmt == 1:
                                pixel = (x * 37 + y * 61 + seed * 11) & 255
                            else:
                                pixel = (((x * 7 + seed * 3) & 31) << 11) | (((y * 11 + seed * 5) & 63) << 5) | ((x * 3 + y * 7 + seed) & 31)
                            row.append(pixel)
                        rows.append(row)
                        if fmt == 0:
                            wire.extend(sum(v << x for x, v in enumerate(row)).to_bytes(4, "little"))
                        elif fmt == 1:
                            wire.extend(row)
                        else:
                            for pixel in row:
                                wire.extend(pixel.to_bytes(2, "little"))
                    roi = [row[1:-1] for row in rows[1:-1]]
                    unit = 64 if fmt == 2 else 256
                    channels = ([[(p >> 11) & 31 for p in row] for row in roi],
                                [[(p >> 5) & 63 for p in row] for row in roi],
                                [[p & 31 for p in row] for row in roi]) if fmt == 2 else (roi,)
                    expected = bytearray()
                    for y in range(dh):
                        result_row = []
                        for x in range(dw):
                            values = [area_pixel(c, x, y, fx, fy, unit, fmt == 0) for c in channels]
                            result_row.append((values[0] << 11) | (values[1] << 5) | values[2] if fmt == 2 else values[0])
                        if fmt == 0:
                            expected.extend(sum(v << x for x, v in enumerate(result_row)).to_bytes(4, "little"))
                        elif fmt == 1:
                            expected.extend(result_row)
                        else:
                            for pixel in result_row:
                                expected.extend(pixel.to_bytes(2, "little"))
                    with self.subTest(width=width, height=height, dw=dw, dh=dh, fmt=fmt, seed=seed):
                        result = subprocess.run([str(binary), str(width), str(height), str(dw), str(dh), str(fmt)],
                                                input=wire, capture_output=True, cwd=self.build, env=self.environment)
                        self.assertEqual(result.returncode, 0, result.stderr.decode())
                        self.assertEqual(result.stdout, expected)


def load_tests(loader, tests, pattern):
    return unittest.TestSuite([FractionalAreaReferenceTests("test_fractional_area_scalar_reference")])
