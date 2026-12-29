# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Run the real Python task adapters with controlled public-ABI results."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from test_jpeg_validation import function

ROOT = Path(__file__).resolve().parents[2]


class PythonEspdlTaskTests(unittest.TestCase):
    def test_pose_visibility_and_classification_score_boundary(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("native C++ compiler unavailable")
        source = (ROOT / "modules/py_espdl.cpp").read_text()
        start = source.index("typedef struct {")
        end = source.index("} espdl_object_t;", start) + len("} espdl_object_t;")
        selected = source[start:end] + "\n" + "\n".join(function(source, signature) for signature in (
            "static void espdl_ensure_active(",
            "static esp_vision_libs_detector_config_t detector_config(",
            "static esp_vision_libs_pose_task_config_t pose_config(",
            "static esp_vision_libs_classifier_config_t classifier_config(",
            "static mp_obj_t detection_tuple(",
            "static void append_poses(",
            "static mp_obj_t espdl_detect(",
            "static mp_obj_t espdl_classify(",
        ))
        with tempfile.TemporaryDirectory(prefix="python-espdl-") as directory:
            build = Path(directory)
            (build / "binding.inc").write_text(selected)
            binary = build / "tasks"
            compilation = subprocess.run([
                compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                "-DCONFIG_ESP_VISION_LIBS_ESPDL=1", "-fsanitize=address,undefined",
                "-fno-omit-frame-pointer", "-no-pie", "-I", str(build),
                "-I", str(ROOT / "components/esp_vision_libs/include"),
                str(ROOT / "tools/tests/python_espdl_tasks.cpp"), "-o", str(binary),
            ], capture_output=True, text=True)
            self.assertEqual(compilation.returncode, 0, compilation.stdout + compilation.stderr)
            result = subprocess.run([binary], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
