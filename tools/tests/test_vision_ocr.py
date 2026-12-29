# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check native OCR postprocessing independently of model and RTOS code."""
import ast
import ctypes as C
import math
import random
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


class TextResult(C.Structure):
    _fields_ = [("score", C.c_float), ("bytes", C.c_size_t),
                ("required_bytes", C.c_size_t), ("emitted", C.c_size_t)]


RegionCallback = C.CFUNCTYPE(None, C.c_void_p, C.c_float, C.c_float,
                            C.c_float, C.c_float, C.c_float)


class OcrTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which("cc")
        if not compiler:
            raise unittest.SkipTest("native C compiler unavailable")
        cls.temporary = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temporary.cleanup)
        library = Path(cls.temporary.name) / "ocr.so"
        subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC",
                        "-I", str(ROOT / "components/esp_vision_libs/src"),
                        str(ROOT / "components/esp_vision_libs/src/task/ocr_kernel.c"),
                        str(ROOT / "components/esp_vision_libs/src/evl_utf8.c"),
                        "-lm", "-o", str(library)], check=True, capture_output=True)
        cls.lib = C.CDLL(str(library))
        cls.lib.evl_ocr_scratch_size.argtypes = [C.c_uint32]
        cls.lib.evl_ocr_scratch_size.restype = C.c_size_t
        cls.lib.evl_ocr_regions.argtypes = [C.c_void_p, C.c_uint32, C.c_uint32,
            C.c_float, C.c_float, C.c_float, C.c_float, C.c_void_p, RegionCallback, C.c_void_p]
        cls.lib.evl_ocr_regions.restype = C.c_bool
        cls.lib.evl_ocr_text.argtypes = [C.c_void_p, C.c_size_t, C.c_size_t, C.c_float,
            C.c_void_p, C.c_size_t, C.c_void_p, C.c_size_t, C.POINTER(TextResult)]
        cls.lib.evl_ocr_text.restype = C.c_bool

    def test_streaming_components_match_flood_fill(self):
        rng = random.Random(42)
        for width, height in ((1, 8), (9, 13), (30, 20)):
            for _ in range(12):
                pixels = [100 if rng.random() < .55 else 0 for _ in range(width * height)]
                expected, visited = set(), set()
                for origin, value in enumerate(pixels):
                    if not value or origin in visited:
                        continue
                    pending, component = [origin], []
                    visited.add(origin)
                    while pending:
                        index = pending.pop()
                        x, y = index % width, index // width
                        component.append((x, y))
                        for nx, ny in ((x-1, y), (x+1, y), (x, y-1), (x, y+1)):
                            other = ny * width + nx
                            if 0 <= nx < width and 0 <= ny < height and pixels[other] and other not in visited:
                                visited.add(other)
                                pending.append(other)
                    x0, x1 = min(x for x, _ in component), max(x for x, _ in component)
                    y0, y1 = min(y for _, y in component), max(y for _, y in component)
                    if x1-x0 >= 2 and y1-y0 >= 2:
                        expected.add((x0, y0, x1-x0+1, y1-y0+1))
                data = (C.c_int8 * len(pixels))(*pixels)
                scratch = C.create_string_buffer(self.lib.evl_ocr_scratch_size(width))
                actual = set()

                @RegionCallback
                def emit(_user, x0, y0, x1, y1, _score):
                    actual.add((round(x0 * width), round(y0 * height),
                                round((x1 - x0) * width), round((y1 - y0) * height)))

                status = self.lib.evl_ocr_regions(data, width, height, .01, .5, .5,
                                                  0, scratch, emit, None)
                self.assertTrue(status)
                self.assertEqual(actual, expected)

    def test_ctc_matches_python_example(self):
        # Load just the decoder and its helpers. The example also boots a camera.
        path = ROOT / "example/03-Machine-Learning/00-ESP-DL/pp_ocr_v6.py"
        code = ast.parse(path.read_text(), filename=str(path))
        functions = {"dl_scale", "signed_int8", "first_dict_value", "charset_char", "decode_recognition"}
        constants = {"DATA_TYPE_INT8", "CHARSET_RECORD_SIZE"}
        code.body = [node for node in code.body if (
            isinstance(node, ast.FunctionDef) and node.name in functions
            or isinstance(node, ast.Assign) and isinstance(node.targets[0], ast.Name)
            and node.targets[0].id in constants)]
        scope = {"math": math}
        exec(compile(code, str(path), "exec"), scope)
        dictionary = b"".join(s.encode().ljust(4, b"\0") for s in ("", "A", "你", "𠮷"))
        for exponent in (-7, -3, 0):
            for rows, expected in (
                ([(-1, -1, -2, -128)], ""),
                ([(-128, -5, -5, -6), (-2, -1, -1, -2)], "A"),
                ([(0, -1, 127, -2), (1, 0, -128, 0), (-1, 0, 1, 0), (-3, -2, -1, 0)], "你你𠮷"),
            ):
                data = bytes(value & 255 for row in rows for value in row)
                tensor = ("rec", (1, len(rows), 4), scope["DATA_TYPE_INT8"], exponent, data)
                text, score = scope["decode_recognition"]({"rec": tensor}, dictionary)
                self.assertEqual(text, expected)
                for capacity in (0, 2, 3, 9, 10):
                    with self.subTest(exponent=exponent, text=text, capacity=capacity):
                        result = C.create_string_buffer(capacity + 1)
                        out = TextResult()
                        self.assertTrue(self.lib.evl_ocr_text(
                            data, len(rows), 4, 2.0 ** exponent, dictionary, len(dictionary),
                            result, capacity, C.byref(out)))
                        self.assertEqual(out.emitted, len(text))
                        self.assertEqual(out.required_bytes, len(text.encode()))
                        self.assertEqual(result.raw[:out.bytes].decode(), text.encode()[:capacity].decode(errors="ignore"))
                        self.assertAlmostEqual(out.score, score, places=6)

    def test_full_dictionary_scores_with_colliding_gaps(self):
        classes = 6906
        dictionary = b"X\0\0\0" * classes
        # Include both int8 extremes and gaps mapping to the same cache slot.
        rng = random.Random(31)
        for exponent in (-7, -3, 0):
            rows = [[rng.randint(-128, 126) for _ in range(classes)] for _ in range(3)]
            for i, row in enumerate(rows):
                row[:6] = [-128, 95, 63, 31, -1, -97]
                row[6+i] = 127
            data = bytes(value & 255 for row in rows for value in row)
            out, result = TextResult(), C.create_string_buffer(3)
            self.assertTrue(self.lib.evl_ocr_text(
                data, 3, classes, 2.0 ** exponent, dictionary, len(dictionary),
                result, 3, C.byref(out)))
            self.assertEqual(result.raw, b"XXX")
            score = 0.0
            for row in rows:
                total = 0.0
                for value in row:
                    term = C.c_float(math.exp((value - 127) * 2.0 ** exponent)).value
                    total = C.c_float(total + term).value
                score += 1 / total
            self.assertAlmostEqual(out.score, score / 3, places=7)

    def test_ctc_blank_repetition_and_utf8_truncation(self):
        labels = [1, 1, 0, 1, 2, 2, 0, 3]
        values = [-100] * (len(labels) * 4)
        for row, label in enumerate(labels):
            values[row*4+label] = 100
        data = (C.c_int8 * len(values))(*values)
        dictionary = C.create_string_buffer(b"\0\0\0\0A\0\0\0\xe4\xbd\xa0\0B\0\0\0")
        for capacity, expected, truncated in ((56, "AA你B", False), (4, "AA", True)):
            result = C.create_string_buffer(capacity)
            out = TextResult()
            status = self.lib.evl_ocr_text(data, len(labels), 4, .1, dictionary, 16,
                                           result, capacity, C.byref(out))
            self.assertTrue(status)
            self.assertGreater(out.emitted, 0)
            self.assertGreaterEqual(out.score, .5)
            self.assertEqual(result.raw[:out.bytes].decode("utf8"), expected)
            self.assertEqual(out.required_bytes > out.bytes, truncated)



if __name__ == "__main__":
    unittest.main()
