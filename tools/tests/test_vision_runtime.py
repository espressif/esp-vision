# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Run the production native executor against deterministic lifecycle races."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / "components/esp_vision_runtime"


class VisionRuntimeTests(unittest.TestCase):
    def test_lifecycle(self):
        compiler = shutil.which("cc")
        if not compiler:
            self.skipTest("native C compiler unavailable")
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "runtime"
            subprocess.run([
                compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pthread",
                "-I", str(RUNTIME / "include"),
                "-I", str(RUNTIME / "src"),
                str(RUNTIME / "src/vision_runtime.c"),
                str(ROOT / "tools/tests/native/vision_runtime_test.c"),
                "-o", str(binary),
            ], check=True, capture_output=True, text=True)
            result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_public_synchronous_lifecycle(self):
        compiler = shutil.which("cc")
        if not compiler:
            self.skipTest("native C compiler unavailable")
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "runtime-api"
            subprocess.run([
                compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pthread",
                "-I", str(ROOT / "tools/tests/runtime_rtos_stubs"),
                "-I", str(RUNTIME / "include"),
                "-I", str(RUNTIME / "src"),
                str(RUNTIME / "src/vision_runtime.c"),
                str(RUNTIME / "src/vision_runtime_freertos.c"),
                str(ROOT / "tools/tests/native/runtime_rtos.c"),
                str(ROOT / "tools/tests/native/vision_runtime_api_test.c"),
                "-o", str(binary),
            ], check=True, capture_output=True, text=True)
            result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
