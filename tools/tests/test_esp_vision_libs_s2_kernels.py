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
    def test_detection_task_sources_do_not_require_espdl_headers(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler required")
        libs = ROOT / "components/esp_vision_libs"
        includes = ("include", "src/model", "src/task", "src", "src/port", "src/image")
        args = [compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsyntax-only",
                "-DCONFIG_ESP_VISION_LIBS_ESPDL=1"]
        args += [item for path in includes for item in ("-I", str(libs / path))]
        args += [str(libs / "src/task" / name) for name in ("detector.cpp", "pose.cpp")]
        subprocess.run(args, check=True, capture_output=True, text=True)

    def test_model_preprocessing_does_not_require_espdl_headers(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler required")
        libs = ROOT / "components/esp_vision_libs"
        includes = ("include", "src/model", "src/image", "src", "src/port", "src/image")
        args = [compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsyntax-only",
                "-DCONFIG_ESP_VISION_LIBS_ESPDL=1", "-DCONFIG_ESP_VISION_LIBS_IMAGE=1"]
        args += [item for path in includes for item in ("-I", str(libs / path))]
        args.append(str(libs / "src/model/preprocess.cpp"))
        subprocess.run(args, check=True, capture_output=True, text=True)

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

    def test_espdl_cooperative_schedule(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler required")
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-s2-tests"))
        work.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="espdl-schedule-", dir=work) as directory:
            env = dict(os.environ, TMPDIR=directory, TMP=directory, TEMP=directory)
            binary = Path(directory) / "schedule"
            subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                            "-fno-omit-frame-pointer", "-no-pie", "-I", str(ROOT / "components/esp_vision_libs/src/backends/esp_dl"),
                            str(ROOT / "tools/tests/vision_libs_s2/espdl_schedule_contract.cpp"), "-o", str(binary)],
                           check=True, env=env, capture_output=True, text=True)
            result = subprocess.run([binary], check=True, env=env, capture_output=True, text=True)
            self.assertIn("ESPDL_SCHEDULE_PASS", result.stdout)

    def test_espdl_pie_scope(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler required")
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-s2-tests"))
        work.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="espdl-pie-", dir=work) as directory:
            env = dict(os.environ, TMPDIR=directory, TMP=directory, TEMP=directory)
            binary = Path(directory) / "pie"
            subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-pthread",
                            "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-no-pie",
                            "-I", str(ROOT / "components/esp_vision_libs/src/backends/esp_dl"),
                            str(ROOT / "tools/tests/vision_libs_s2/espdl_pie_contract.cpp"), "-o", str(binary)],
                           check=True, env=env, capture_output=True, text=True)
            result = subprocess.run([binary], check=True, env=env, capture_output=True, text=True)
            self.assertIn("ESPDL_PIE_PASS", result.stdout)

    def test_legacy_tflite_bias_quantization(self):
        compiler = shutil.which("c++")
        self.assertIsNotNone(compiler)
        component = Path(os.environ.get("ESP_VISION_TFLITE_COMPONENT_DIR",
            ROOT / "example/09-Native-Libs/validation/managed_components/espressif__esp-tflite-micro"))
        flatbuffers = component / "third_party/flatbuffers/include"
        if not flatbuffers.is_dir():
            self.skipTest("Set ESP_VISION_TFLITE_COMPONENT_DIR to the pinned TFLite component")
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-s2-tests"))
        work.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="tflite-quant-", dir=work) as directory:
            binary = Path(directory) / "quantization_contract"
            env = dict(os.environ, TMPDIR=directory, TMP=directory, TEMP=directory)
            subprocess.run([compiler, "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror",
                            "-I", str(component), "-I", str(flatbuffers),
                            "-I", str(ROOT / "components/esp_vision_libs/src/model"),
                            "-I", str(ROOT / "components/esp_vision_libs/src/backends/tflite"),
                            "-I", str(ROOT / "components/esp_vision_libs/src/backends/esp_dl"),
                            str(ROOT / "tools/tests/vision_libs_s2/tflite_quantization_contract.cpp"),
                            "-o", str(binary)], check=True, env=env, capture_output=True, text=True)
            result = subprocess.run([binary, str(ROOT / "models/tflite/person_detect/person_detect.tflite")],
                                    check=True, env=env, capture_output=True, text=True)
            self.assertIn("VISION_LIBS_S2_TFLITE_QUANTIZATION_PASS legacy=14 rejected=16", result.stdout)

    def test_detection_score_endpoints_use_probability_semantics(self):
        compiler = shutil.which("c++")
        self.assertIsNotNone(compiler)
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-s2-tests"))
        work.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="score-endpoints-", dir=work) as directory:
            build = Path(directory)
            env = dict(os.environ, TMPDIR=directory, TMP=directory, TEMP=directory,
                       UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")
            source = (ROOT / "components/esp_vision_libs/src/backends/esp_dl/postprocess.cpp").read_text()
            start = source.index("static int raw(")
            end = source.index("static bool integer(", start)
            declarations = (ROOT / "components/esp_vision_libs/src/task/postprocess.hpp").read_text()
            declaration_start = declarations.index("struct evl_candidate {")
            declaration_end = declarations.index("};", declaration_start) + 2
            detection_start = source.index("esp_vision_libs_detection_t evl_detection(")
            detection_end = source.index("esp_vision_libs_status_t evl_pose_points(", detection_start)
            (build / "score_helpers.inc").write_text(source[start:end] + declarations[declaration_start:declaration_end] + "\n" + source[detection_start:detection_end])
            binary = build / "score_endpoints"
            subprocess.run([compiler, "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror",
                            "-DCONFIG_ESP_VISION_LIBS_IMAGE=1", "-DCONFIG_ESP_VISION_LIBS_ESPDL=1",
                            "-fsanitize=undefined,float-cast-overflow", "-I", str(build),
                            "-I", str(ROOT / "components/esp_vision_libs/include"),
                            str(ROOT / "tools/tests/vision_libs_s2/score_endpoint_contract.cpp"),
                            "-o", str(binary)], check=True, env=env, capture_output=True, text=True)
            result = subprocess.run([binary], check=True, env=env, capture_output=True, text=True)
            self.assertIn("VISION_LIBS_S2_SCORE_ENDPOINT_PASS", result.stdout)

    def test_ctc_confidence_regions_and_utf8(self):
        compiler = shutil.which("cc")
        self.assertIsNotNone(compiler)
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-s2-tests"))
        work.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="kernels-", dir=work) as directory:
            build = Path(directory)
            env = dict(os.environ, TMPDIR=directory, TMP=directory, TEMP=directory)
            kernel = ROOT / "components/esp_vision_libs/src/task"
            binary = build / "ocr_contract"
            subprocess.run([compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-I", str(kernel), "-I", str(ROOT / "components/esp_vision_libs/src"),
                            str(kernel / "ocr_kernel.c"),
                            str(ROOT / "components/esp_vision_libs/src/evl_utf8.c"),
                            str(ROOT / "tools/tests/vision_libs_s2/ocr_kernel_contract.c"),
                            "-lm", "-o", str(binary)], check=True, env=env, capture_output=True, text=True)
            result = subprocess.run([binary], check=True, env=env, capture_output=True, text=True)
            self.assertIn("VISION_LIBS_S2_OCR_KERNEL_PASS", result.stdout)

    def test_real_espdl_schema_and_corrupted_offsets(self):
        compiler = shutil.which("c++")
        self.assertIsNotNone(compiler)
        schema = ROOT / "components/esp_vision_libs/src/backends/esp_dl/third_party/espdl_schema"
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-s2-tests"))
        work.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="verifier-", dir=work) as directory:
            build = Path(directory)
            env = dict(os.environ, TMPDIR=directory, TMP=directory, TEMP=directory)
            binary = build / "verifier_contract"
            compilation = subprocess.run([
                compiler, "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                "-I", str(schema),
                "-I", str(ROOT / "components/esp_vision_libs/src/model"),
                "-I", str(ROOT / "components/esp_vision_libs/src/backends/tflite"),
                "-I", str(ROOT / "components/esp_vision_libs/src/backends/esp_dl"),
                str(ROOT / "tools/tests/vision_libs_s2/espdl_verifier_contract.cpp"),
                "-o", str(binary),
            ], env=env, capture_output=True, text=True)
            self.assertEqual(compilation.returncode, 0, compilation.stdout + compilation.stderr)
            assets = sorted((ROOT / "models").rglob("*.espdl"))
            self.assertGreaterEqual(len(assets), 10)
            result = subprocess.run([binary, *assets], env=env, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual(result.stdout.count("S2_VERIFIER_PASS"), len(assets))
