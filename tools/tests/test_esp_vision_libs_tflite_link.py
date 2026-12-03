# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise model labels with TFLite enabled and no ESP-DL/OCR object."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
LIBS = ROOT / "components/esp_vision_libs"
FIXTURES = ROOT / "tools/tests/vision_libs"


class TfliteOnlyLabelsTest(unittest.TestCase):
    def test_configured_source_selection(self):
        cmake = shutil.which("cmake")
        if not cmake:
            self.skipTest("CMake is required")
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-tflite-tests"))
        work.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="sources-", dir=work) as directory:
            build = Path(directory)
            env = dict(os.environ, TMPDIR=directory, TMP=directory, TEMP=directory)
            # Execute the production source-selection section under CMake; no
            # IDF backend is needed to inspect the resulting conditional list.
            source = (LIBS / "CMakeLists.txt").read_text().split("idf_component_register(", 1)[0]
            source = source.replace("${CMAKE_CURRENT_LIST_DIR}", str(LIBS))
            script = build / "sources.cmake"
            script.write_text(source + '\nmessage("EVL_SELECTED=${evl_sources}")\n')
            for profile, image, espdl, tflite in (("foundation", 0, 0, 0), ("image", 1, 0, 0),
                                                   ("tflite", 1, 0, 1), ("espdl", 1, 1, 0),
                                                   ("both", 1, 1, 1)):
                with self.subTest(profile=profile):
                    run = subprocess.run([cmake, f"-DCONFIG_ESP_VISION_LIBS_IMAGE={image}",
                                          f"-DCONFIG_ESP_VISION_LIBS_ESPDL={espdl}",
                                          f"-DCONFIG_ESP_VISION_LIBS_TFLITE={tflite}", "-P", str(script)],
                                         check=True, env=env, capture_output=True, text=True)
                    selected = run.stderr.split("EVL_SELECTED=", 1)[1].strip().split(";")
                    self.assertEqual(selected.count("src/evl_utf8.c"), int(bool(espdl or tflite)))
                    self.assertEqual(selected.count("src/task/ocr_kernel.c"), espdl)

    def test_labels_link_and_utf8_without_ocr(self):
        cc, cxx, nm = shutil.which("cc"), shutil.which("c++"), shutil.which("nm")
        if not all((cc, cxx, nm)):
            self.skipTest("C/C++ compilers and nm are required")
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-tflite-tests"))
        work.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="tflite-labels-", dir=work) as directory:
            build = Path(directory)
            env = dict(os.environ, TMPDIR=directory, TMP=directory, TEMP=directory)
            (build / "sdkconfig.h").write_text("#pragma once\n")
            dirs = (LIBS / "include", LIBS / "src", LIBS / "src/image", LIBS / "src/port",
                    LIBS / "src/model", LIBS / "src/task", FIXTURES, build)
            includes = [entry for path in dirs for entry in ("-I", str(path))]
            flags = ["-O1", "-Wall", "-Wextra", "-Werror", "-ffunction-sections", "-fdata-sections",
                     "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-no-pie",
                     "-DCONFIG_ESP_VISION_LIBS_IMAGE=1", "-DCONFIG_ESP_VISION_LIBS_TFLITE=1", *includes]
            objects = {}
            for name, source in (("context", LIBS / "src/context.c"),
                                 ("utf8", LIBS / "src/evl_utf8.c"),
                                 ("host_port", FIXTURES / "host_port.c")):
                obj = build / f"{name}.o"
                subprocess.run([cc, "-std=c11", *flags, "-c", str(source), "-o", str(obj)],
                               check=True, env=env, capture_output=True, text=True)
                objects[name] = obj
            output = build / "tflite_labels_contract"
            command = [cxx, "-std=c++17", *flags, str(LIBS / "src/model/model.cpp"), str(LIBS / "src/task/classifier.cpp"),
                       str(ROOT / "tools/tests/vision_libs_s2/tflite_labels_contract.cpp"),
                       str(objects["context"]), str(objects["host_port"]),
                       "-Wl,--gc-sections", "-pthread", "-o", str(output)]
            # Without the shared validator this exact production model-load path
            # must fail to link, matching the original TFLite-only regression.
            missing = subprocess.run(command, env=env, capture_output=True, text=True)
            self.assertNotEqual(missing.returncode, 0)
            self.assertIn("evl_utf8_valid", missing.stderr)
            command.insert(-4, str(objects["utf8"]))
            subprocess.run(command, check=True, env=env, capture_output=True, text=True)
            result = subprocess.run([str(output)], check=True, env=env, capture_output=True, text=True)
            self.assertIn("TFLITE_LABELS_CONTRACT_PASS", result.stdout)
            symbols = subprocess.check_output([nm, "--defined-only", str(output)], text=True)
            self.assertEqual(sum(line.endswith(" evl_utf8_valid") for line in symbols.splitlines()), 1)
            self.assertNotIn(" evl_ocr_", symbols)


if __name__ == "__main__":
    unittest.main()
