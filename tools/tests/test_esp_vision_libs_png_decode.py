# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise the private PNG decoder with independently constructed pixels."""
import os
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib
from pathlib import Path

from tools.tests.test_esp_vision_libs_png_preflight import header
from tools.tests.test_esp_vision_libs_png_stream import chunk

ROOT = Path(__file__).resolve().parents[2]
COMPONENT = ROOT / "components/esp_vision_libs"
FIXTURE = ROOT / "tools/tests/vision_libs"
PASSES = ((0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4),
          (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2))
FORMATS = {0: (1, (1, 2, 4, 8, 16)), 2: (3, (8, 16)), 3: (1, (1, 2, 4, 8)),
           4: (2, (8, 16)), 6: (4, (8, 16))}


def value(x, y, channel, depth):
    return (x * 1297 + y * 449 + channel * 1999 + 97) % (1 << depth)


def filter_row(row, prior, bpp, kind):
    def paeth(a, b, c):
        p = a + b - c
        distances = (abs(p - a), abs(p - b), abs(p - c))
        return (a, b, c)[distances.index(min(distances))]
    encoded = bytearray()
    for i, raw in enumerate(row):
        left = row[i - bpp] if i >= bpp else 0
        above = prior[i] if prior else 0
        upper_left = prior[i - bpp] if prior and i >= bpp else 0
        predictor = (0, left, above, (left + above) // 2, paeth(left, above, upper_left))[kind]
        encoded.append((raw - predictor) & 255)
    return bytes([kind]) + encoded


def make_png(color, depth, width, height, interlace, filter_kind=0, transparency=True):
    channels = FORMATS[color][0]
    rows = bytearray()
    for sx, sy, dx, dy in (PASSES if interlace else ((0, 0, 1, 1),)):
        if sx >= width:
            continue
        prior = None
        for y in range(sy, height, dy):
            samples = [value(x, y, c, depth) for x in range(sx, width, dx) for c in range(channels)]
            packed = bytearray((len(samples) * depth + 7) // 8)
            for i, v in enumerate(samples):
                if depth == 16:
                    packed[i * 2:i * 2 + 2] = struct.pack(">H", v)
                elif depth == 8:
                    packed[i] = v
                else:
                    packed[i * depth // 8] |= v << (8 - depth - (i * depth) % 8)
            rows.extend(filter_row(packed, prior, max(1, (channels * depth + 7) // 8), filter_kind))
            prior = packed
    result = header(width, height, depth, color, interlace=interlace)
    if color == 3:
        result += chunk(b"PLTE", bytes(i % 256 for i in range((1 << depth) * 3)))
        result += chunk(b"tRNS", bytes((i * 37) % 256 for i in range(min(7, 1 << depth))))
    elif color == 0 and transparency:
        result += chunk(b"tRNS", struct.pack(">H", value(0, 0, 0, depth)))
    elif color == 2 and transparency:
        result += chunk(b"tRNS", struct.pack(">HHH", *(value(0, 0, i, depth) for i in range(3))))
    return result + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND")


def expected(color, depth, width, height, gray, transparency=True):
    maximum = 65535
    def normalize(v, bits):
        limit = (1 << bits) - 1
        return (v * maximum + limit // 2) // limit
    def blend(c, alpha, background):
        return ((c * alpha + background * 257 * (maximum - alpha)) * 255 + maximum * maximum // 2) // (maximum * maximum)
    result = bytearray()
    for y in range(height):
        for x in range(width):
            raw = [value(x, y, c, depth) for c in range(FORMATS[color][0])]
            alpha = maximum
            if color == 3:
                index = raw[0]
                rgb = [((index * 3 + i) % 256) * 257 for i in range(3)]
                if index < min(7, 1 << depth):
                    alpha = ((index * 37) % 256) * 257
            elif color in (0, 4):
                rgb = [normalize(raw[0], depth)] * 3
                if color == 4:
                    alpha = normalize(raw[1], depth)
                elif transparency and raw[0] == value(0, 0, 0, depth):
                    alpha = 0
            else:
                rgb = [normalize(v, depth) for v in raw[:3]]
                if color == 6:
                    alpha = normalize(raw[3], depth)
                elif transparency and raw == [value(0, 0, i, depth) for i in range(3)]:
                    alpha = 0
            r, g, b = [blend(v, alpha, bg) for v, bg in zip(rgb, (17, 83, 211))]
            if gray:
                result.append((38 * r + 75 * g + 15 * b) >> 7)
            else:
                result.extend((((r & 248) << 8) | ((g & 252) << 3) | (b >> 3)).to_bytes(2, "little"))
    return bytes(result)


class PngDecodeTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cc = shutil.which("cc")
        if not cc:
            raise unittest.SkipTest("C compiler required")
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-tests"))
        work.mkdir(parents=True, exist_ok=True)
        cls.temp = tempfile.TemporaryDirectory(prefix="png-decode-", dir=work)
        cls.addClassCleanup(cls.temp.cleanup)
        cls.binary = Path(cls.temp.name) / "decode"
        includes = [COMPONENT / "include", COMPONENT / "src", COMPONENT / "src/port",
                    COMPONENT / "src/backends/png", FIXTURE]
        includes.extend(Path(p) for p in os.environ.get("EVL_PNG_TEST_INCLUDES", "").split(os.pathsep) if p)
        flags = [item for path in includes for item in ("-I", str(path))]
        libs = os.environ.get("EVL_PNG_TEST_LIBRARIES", "-lpng:-lz").split(os.pathsep)
        cls.concurrent_binary = Path(cls.temp.name) / "concurrent"
        sanitizer = (["-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-no-pie"]
                     if os.environ.get("EVL_PNG_TEST_SANITIZE") == "1" else [])
        for fixture, binary in (("png_decode_contract.c", cls.binary), ("png_concurrency.c", cls.concurrent_binary)):
            command = [cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic-errors", "-pthread", *sanitizer, *flags,
                       str(FIXTURE / fixture), str(FIXTURE / "host_port.c"),
                       str(COMPONENT / "src/context.c"), str(COMPONENT / "src/backends/png/png_decode.c"),
                       str(COMPONENT / "src/backends/png/png_stream.c"), *libs, "-lm", "-o", str(binary)]
            result = subprocess.run(command, capture_output=True, text=True,
                                    env={**os.environ, "TMPDIR": cls.temp.name, "TMP": cls.temp.name, "TEMP": cls.temp.name})
            if result.returncode:
                raise AssertionError(result.stderr)
        cls.input = Path(cls.temp.name) / "image.png"

    def decode(self, data, width, height, gray=False, fail_at=0, memory_mode=0):
        self.input.write_bytes(data)
        result = subprocess.run([str(self.binary), str(self.input), str(width), str(height), str(int(gray)), str(fail_at), str(memory_mode)],
                                capture_output=True, check=True)
        status, calls = map(int, result.stderr.split())
        return status, calls, result.stdout

    def test_all_formats_depths_interlace_and_output_formats(self):
        for color, (_, depths) in FORMATS.items():
            for depth in depths:
                for width, height in ((1, 1), (1, 9), (9, 1), (4, 3), (13, 11)):
                    for interlace in (0, 1):
                        image = make_png(color, depth, width, height, interlace)
                        for gray in (False, True):
                            with self.subTest(color=color, depth=depth, width=width, height=height, interlace=interlace, gray=gray):
                                status, _, output = self.decode(image, width, height, gray)
                                self.assertEqual(status, 0)
                                self.assertEqual(output, expected(color, depth, width, height, gray))

    def test_allocation_failure_unwinds(self):
        image = make_png(6, 16, 13, 11, True)
        status, count, _ = self.decode(image, 13, 11)
        self.assertEqual(status, 0)
        self.assertGreater(count, 0)
        for failure in range(1, count + 1):
            with self.subTest(failure=failure):
                self.assertEqual(self.decode(image, 13, 11, fail_at=failure)[0], 3)
        status, _, output = self.decode(image, 13, 11, memory_mode=1)
        self.assertEqual(status, 0)
        self.assertEqual(output, expected(6, 16, 13, 11, False))
        self.assertEqual(self.decode(image, 13, 11, memory_mode=2)[0], 3)

    def test_opaque_8bit_rows(self):
        for color in (0, 2):
            for gray in (False, True):
                with self.subTest(color=color, gray=gray):
                    image = make_png(color, 8, 319, 7, False, 4, transparency=False)
                    status, _, output = self.decode(image, 319, 7, gray)
                    self.assertEqual(status, 0)
                    self.assertEqual(output, expected(color, 8, 319, 7, gray, transparency=False))

    def test_filters_and_multiple_idat(self):
        for interlace in (0, 1):
            for kind in range(5):
                image = make_png(6, 16, 13, 11, interlace, kind)
                pos = image.index(b"IDAT") - 4
                length = struct.unpack(">I", image[pos:pos + 4])[0]
                payload = image[pos + 8:pos + 8 + length]
                split = len(payload) // 2
                image = (image[:pos] + chunk(b"IDAT", payload[:split]) + chunk(b"IDAT") +
                         chunk(b"IDAT", payload[split:]) + chunk(b"fdAT", b"ignored") + image[pos + 12 + length:])
                with self.subTest(interlace=interlace, filter=kind):
                    status, _, output = self.decode(image, 13, 11)
                    self.assertEqual(status, 0)
                    self.assertEqual(output, expected(6, 16, 13, 11, False))

    def test_concurrent_contexts(self):
        self.input.write_bytes(make_png(6, 16, 13, 11, True))
        result = subprocess.run([str(self.concurrent_binary), str(self.input)], capture_output=True, check=True, timeout=30)
        self.assertEqual(result.stdout, expected(6, 16, 13, 11, False))

    def test_corruption_and_tail(self):
        image = make_png(6, 8, 4, 3, False)
        for bad in (image[:-1], image + b"tail", image[:-5] + bytes([image[-5] ^ 1]) + image[-4:]):
            self.assertEqual(self.decode(bad, 4, 3)[0], 8)
        unknown = image[:33] + chunk(b"ABCD", b"extension") + image[33:]
        self.assertEqual(self.decode(unknown, 4, 3)[0], 2)
        short_palette = (header(1, 1, 8, 3) + chunk(b"PLTE", b"\x01\x02\x03") +
                         chunk(b"IDAT", zlib.compress(b"\0\1")) + chunk(b"IEND"))
        self.assertEqual(self.decode(short_palette, 1, 1)[0], 8)
        prefix = header(1, 1, 8, 0)
        for data in (zlib.compress(b"\0\0") + b"extra", zlib.compress(b"\0\0\0"),
                     zlib.compress(b"\0")):
            self.assertEqual(self.decode(prefix + chunk(b"IDAT", data) + chunk(b"IEND"), 1, 1)[0], 8)


if __name__ == "__main__":
    unittest.main()
