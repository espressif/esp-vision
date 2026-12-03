# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Host tensor and workspace contract for native model preprocessing."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from test_esp_vision_libs_s2 import cmake_list

ROOT = Path(__file__).resolve().parents[2]
LIBS = ROOT / "components/esp_vision_libs"
PREPROCESS = LIBS / "src/model/preprocess.cpp"
FIXTURES = ROOT / "tools/tests/vision_libs_s2"
PORT = ROOT / "tools/tests/vision_libs"

# Frozen result stream from the generic preprocessor at 48f40319. The fixture
# serializes status, inverse scale, padding offsets and every output tensor byte.
GOLDEN = {
    False: "e1f53b78dab00ecc18c32acc549438ee4b7fffb0cd4f785a99f0abe3fedda925",
    True: "5a0ed5ee4e7d7f03f8b501b97c09dfbb537ce752177887970b10e941a124a6e8",
}


# The separate nearest series is frozen from the scalar path at 6f50e992.
NEAREST_GOLDEN = {
    False: "e56242d4d62d90e56b73a0106f7bd5742a979ac2b068b0b5c533060ffa2e9633",
    True: "ee62c317756a9bc26cf6ece7c3f7ee79ee1c7e51b1344303eab530ab7b6cf6d6",
}


def run_fixture(source=PREPROCESS, *, half_up=False, sanitize=False, expect_optimized=True, nearest=False, image_api=False, tflite_only=False, detector_api=False, pose_api=False, ocr_api=False, ocr_rec_api=False):
    cc, cxx = shutil.which("cc"), shutil.which("c++")
    if not cc or not cxx:
        raise unittest.SkipTest("C and C++ compilers required")
    work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-preprocess-tests"))
    work.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="preprocess-", dir=work) as tmp:
        build = Path(tmp)
        env = dict(os.environ, TMPDIR=tmp, TMP=tmp, TEMP=tmp)
        def command(args):
            result = subprocess.run(args, cwd=build, env=env, capture_output=True, timeout=90)
            if result.returncode:
                raise AssertionError(f"{args} failed ({result.returncode}):\n" + result.stderr.decode(errors="replace"))
            return result

        manifest = (LIBS / "src/image/image.cmake").read_text()
        includes = [LIBS / part for part in ("src", "src/model", "src/task", "src/image", "src/port")]
        includes += [LIBS / name for name in cmake_list(manifest, "EVL_IMAGE_INCLUDE_DIRS")]
        includes += [LIBS / "include", LIBS / "src/backends/esp_dl", PORT, FIXTURES / "preprocess_stubs"]
        flags = ["-Wall", "-Wextra", "-Werror", "-ffunction-sections", "-fdata-sections", "-ffp-contract=off"]
        flags += ["-O1" if sanitize else "-O2", "-DCONFIG_ESP_VISION_LIBS_IMAGE=1",
                  "-DCONFIG_ESP_VISION_LIBS_TFLITE=1" if tflite_only else "-DCONFIG_ESP_VISION_LIBS_ESPDL=1"]
        flags += [item for include in includes for item in ("-I", str(include))]
        sanitizers = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-pie"] if sanitize else []
        if sanitize:
            env.update(ASAN_OPTIONS="detect_leaks=1", UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")
        flags += sanitizers
        if half_up:
            flags += ["-DTEST_ROUND_HALF_UP=1"]
        objects = []
        for file in (LIBS / "src/context.c", LIBS / "src/image/image_pixels.c",
                     LIBS / "src/image/image_layout.c", LIBS / "src/backends/imlib/image/image_color.c", PORT / "host_port.c"):
            obj = build / (file.stem + ".o")
            extra = (["-D" + value for value in cmake_list(manifest, "EVL_IMAGE_DEFINITIONS")]
                     if file.name == "image_color.c" else [])
            command([cc, "-std=gnu11", *flags, *extra, "-c", str(file), "-o", str(obj)])
            objects.append(str(obj))
        if ocr_api or ocr_rec_api:
            for file in (LIBS / "src/task/ocr_kernel.c", LIBS / "src/evl_utf8.c"):
                obj = build / (file.stem + ".o")
                command([cc, "-std=gnu11", *flags, "-c", str(file), "-o", str(obj)])
                objects.append(str(obj))
        binary = build / "preprocess_contract"
        linker = ["-no-pie"] if sanitize else []
        fixture = "ocr_recognizer_api_contract.cpp" if ocr_rec_api else "ocr_detector_api_contract.cpp" if ocr_api else "pose_api_contract.cpp" if pose_api else "detector_api_contract.cpp" if detector_api else "image_inference_contract.cpp" if image_api else "preprocess_contract.cpp"
        model_sources = [str(LIBS / "src/model/model.cpp")] if image_api or detector_api or pose_api or ocr_api or ocr_rec_api else []
        if image_api:
            model_sources.append(str(LIBS / "src/task/classifier.cpp"))
        if detector_api:
            model_sources.append(str(LIBS / "src/task/detector.cpp"))
        if ocr_rec_api:
            model_sources.append(str(LIBS / "src/task/ocr_recognizer.cpp"))
        if ocr_api:
            model_sources.append(str(LIBS / "src/task/ocr_detector.cpp"))
        if pose_api:
            model_sources.append(str(LIBS / "src/task/pose.cpp"))
        backend_sources = [] if tflite_only else [str(LIBS / "src/backends/esp_dl/preprocess.cpp")]
        command([cxx, "-std=c++17", *flags, *linker, str(source), *backend_sources, *model_sources, str(FIXTURES / fixture),
                 *objects, "-Wl,--gc-sections", "-pthread", "-o", str(binary)])
        args = [str(binary)]
        if nearest:
            args.append("nearest")
        if expect_optimized:
            args.append("optimized")
        result = command(args)
        if ocr_rec_api:
            if b"OCR_RECOGNIZER_API_PASS" not in result.stdout:
                raise AssertionError(result.stdout.decode(errors="replace"))
        elif ocr_api:
            if b"OCR_DETECTOR_API_PASS" not in result.stdout:
                raise AssertionError(result.stdout.decode(errors="replace"))
        elif pose_api:
            if b"POSE_API_PASS" not in result.stdout:
                raise AssertionError(result.stdout.decode(errors="replace"))
        elif detector_api:
            if b"DETECTOR_API_PASS" not in result.stdout:
                raise AssertionError(result.stdout.decode(errors="replace"))
        elif image_api:
            if b"IMAGE_INFERENCE_PASS" not in result.stdout:
                raise AssertionError(result.stdout.decode(errors="replace"))
        elif b"preprocess_contract PASS" not in result.stderr:
            raise AssertionError(result.stderr.decode(errors="replace"))
        return result.stdout


class EspVisionLibsPreprocessTests(unittest.TestCase):
    def test_ocr_recognizer_admission_and_publication(self):
        run_fixture(sanitize=True, ocr_rec_api=True, expect_optimized=False)

    def test_ocr_detector_admission_and_publication(self):
        run_fixture(sanitize=True, ocr_api=True, expect_optimized=False)

    def test_pose_admission_and_publication(self):
        run_fixture(sanitize=True, pose_api=True, expect_optimized=False)

    def test_detector_admission_and_publication(self):
        run_fixture(sanitize=True, detector_api=True, expect_optimized=False)

    def test_image_inference_preprocess_and_geometry(self):
        for tflite_only in (False, True):
            with self.subTest(tflite_only=tflite_only):
                run_fixture(sanitize=True, image_api=True, expect_optimized=False, tflite_only=tflite_only)

    def test_preprocess_equivalence_and_workspace(self):
        for half_up in (False, True):
            for sanitize in (False, True):
                with self.subTest(half_up=half_up, sanitize=sanitize):
                    data = run_fixture(half_up=half_up, sanitize=sanitize)
                    self.assertEqual(hashlib.sha256(data).hexdigest(), GOLDEN[half_up])


    def test_nearest_rgb565_int8_equivalence(self):
        for half_up in (False, True):
            for sanitize in (False, True):
                with self.subTest(half_up=half_up, sanitize=sanitize):
                    data = run_fixture(nearest=True, half_up=half_up, sanitize=sanitize)
                    self.assertEqual(hashlib.sha256(data).hexdigest(), NEAREST_GOLDEN[half_up])


if __name__ == "__main__":
    unittest.main()
