# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Independent controlled-tensor numeric tests for pure native kernels."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class NativeKernelTests(unittest.TestCase):
    def test_barcode_task_does_not_require_zxing_headers(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler required")
        libs = ROOT / "components/esp_vision_libs"
        includes = ("include", "src/task", "src", "src/port", "src/image")
        args = [compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsyntax-only",
                "-DCONFIG_ESP_VISION_LIBS_BARCODE=1"]
        args += [item for path in includes for item in ("-I", str(libs / path))]
        args.append(str(libs / "src/task/barcode.cpp"))
        subprocess.run(args, check=True, capture_output=True, text=True)
