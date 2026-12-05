# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Run the shared JPEG fixtures against the independently distributed Libs entry."""
import ctypes
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

try:
    from . import test_jpeg_validation as fixtures
except ImportError:  # unittest discovery loads this file as a top-level module.
    import test_jpeg_validation as fixtures

ROOT = Path(__file__).resolve().parents[2]


class LibsJpegValidationTests(fixtures.JpegValidationTests):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which("cc")
        if not compiler:
            raise unittest.SkipTest("native C compiler unavailable")
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-jpeg-tests"))
        work.mkdir(parents=True, exist_ok=True)
        cls.directory = tempfile.TemporaryDirectory(prefix="jpeg-validation-", dir=work)
        cls.addClassCleanup(cls.directory.cleanup)
        library = Path(cls.directory.name) / "libs_jpeg.so"
        include = ROOT / "components/esp_vision_libs/include"
        source = ROOT / "components/esp_vision_libs/src/image/jpeg_validate.c"
        subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC",
                        "-I", str(include), str(source), "-o", str(library)],
                       check=True, capture_output=True, text=True)
        cls.library = ctypes.CDLL(str(library))
        cls.validate = cls.library.esp_vision_libs_jpeg_validate
        cls.validate.argtypes = [ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t,
                                 ctypes.c_uint32, ctypes.c_uint32]
        cls.validate.restype = ctypes.c_bool

    def test_entropy_is_not_decoded_by_structure_check(self):
        sos = next(item for item in fixtures.header_segments(fixtures.BASELINE) if item[0] == 0xDA)
        # The validator accepts replacement entropy without proving that it
        # reconstructs the original pixels (or that a decoder accepts it).
        replacement = fixtures.BASELINE[:sos[3]] + b"\x00" + b"\xff\xd9"
        self.assertNotEqual(replacement, fixtures.BASELINE)
        self.assertTrue(self.accepts(replacement))
