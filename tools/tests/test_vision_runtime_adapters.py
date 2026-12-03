# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Native Runtime lifecycle and model adapter contracts."""
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / "components/esp_vision_runtime"
FIXTURES = ROOT / "tools/tests/vision_runtime"
RUNTIME_STUBS = ROOT / "tools/tests/runtime_rtos_stubs"


def work_root():
    configured = os.environ.get("ESP_VISION_WORK_DIR")
    if configured:
        return Path(configured)
    return ROOT.parent / ".esp-vision/s3-tests"


class RuntimeAdapterContractTests(unittest.TestCase):
    def test_public_runtime_contract_with_native_executor(self):
        cc = shutil.which("cc")
        nm = shutil.which("nm")
        if not cc or not nm:
            self.skipTest("host C compiler and nm are required")

        work = work_root()
        work.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="runtime-adapter-", dir=work) as temporary:
            build = Path(temporary)
            environment = dict(
                os.environ,
                TMPDIR=str(build),
                TMP=str(build),
                TEMP=str(build),
            )
            sources = (
                RUNTIME / "src/vision_runtime.c",
                RUNTIME / "src/vision_runtime_freertos.c",
                ROOT / "tools/tests/native/runtime_rtos.c",
                FIXTURES / "runtime_adapter_contract.c",
            )
            objects = []
            dependencies = []
            for index, source in enumerate(sources):
                obj = build / f"runtime-{index}.o"
                dep = build / f"runtime-{index}.d"
                result = subprocess.run(
                    [
                        cc,
                        "-std=c11",
                        "-Wall",
                        "-Wextra",
                        "-Werror",
                        "-pthread",
                        "-MMD",
                        "-MF",
                        str(dep),
                        "-I",
                        str(RUNTIME_STUBS),
                        "-I",
                        str(RUNTIME / "include"),
                        "-I",
                        str(RUNTIME / "src"),
                        "-c",
                        str(source),
                        "-o",
                        str(obj),
                    ],
                    cwd=build,
                    env=environment,
                    capture_output=True,
                    text=True,
                    timeout=60,
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                objects.append(obj)
                dependencies.append(dep)

            binary = build / "runtime-adapter-contract"
            result = subprocess.run(
                [cc, "-pthread", *(str(obj) for obj in objects), "-o", str(binary)],
                cwd=build,
                env=environment,
                capture_output=True,
                text=True,
                timeout=60,
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run(
                [str(binary)], cwd=build, env=environment, capture_output=True, text=True, timeout=20
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("ESP-VISION Runtime S3 adapter contract: PASS", result.stdout)

            dep_text = " ".join(path.read_text().replace("\\\n", " ") for path in dependencies)
            self.assertNotRegex(dep_text, r"(?:^|[/\\])(?:py|micropython)(?:[/\\])|qstr")
            undefined = subprocess.run(
                [nm, "-u", *(str(obj) for obj in objects)],
                cwd=build,
                env=environment,
                capture_output=True,
                text=True,
                timeout=20,
            )
            self.assertEqual(undefined.returncode, 0, undefined.stdout + undefined.stderr)
            self.assertNotRegex(undefined.stdout, r"\b(?:mp_|nlr_|qstr_|lua_)[A-Za-z0-9_]*")

    def test_public_runtime_exposes_only_idle_running_closed(self):
        header = (RUNTIME / "include/esp_vision_runtime.h").read_text()
        enum_body = header.split("typedef enum {", 1)[1].split("} esp_vision_runtime_state_t;", 1)[0]
        states = re.findall(r"ESP_VISION_RUNTIME_[A-Z_]+", enum_body)
        self.assertEqual(
            states,
            ["ESP_VISION_RUNTIME_IDLE", "ESP_VISION_RUNTIME_RUNNING", "ESP_VISION_RUNTIME_CLOSED"],
        )
        self.assertNotRegex(header, r"ESP_VISION_RUNTIME_[A-Z_]*PAUSE[A-Z_]*")
        self.assertNotRegex(header, r"esp_vision_runtime_(?:pause|resume)")


class RuntimeModelsAdapterContractTests(unittest.TestCase):
    def test_model_adapter_respects_selected_backends(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("host C++ compiler is required")
        work = work_root()
        work.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="runtime-features-", dir=work) as temporary:
            for backend_flags in ((), ("TFLITE",), ("ESPDL",), ("ESPDL", "TFLITE", "TRACKING")):
                with self.subTest(backends=backend_flags):
                    result = subprocess.run([
                        compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        *(f"-DCONFIG_ESP_VISION_LIBS_{name}=1" for name in backend_flags),
                        "-I", str(FIXTURES / "stubs"), "-I", str(RUNTIME_STUBS),
                        "-I", str(RUNTIME / "include"), "-I", str(RUNTIME / "src"),
                        "-I", str(ROOT / "components/esp_vision_libs/include"),
                        "-c", str(RUNTIME / "src/vision_models.cpp"),
                        "-o", str(Path(temporary) / "adapter.o"),
                    ], capture_output=True, text=True, timeout=60)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_production_model_adapter_ocr_tensor_and_topk_contracts(self):
        cc, cxx = shutil.which("cc"), shutil.which("c++")
        if not cc or not cxx:
            self.skipTest("host C and C++ compilers are required")

        work = work_root()
        work.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="runtime-model-adapter-", dir=work) as temporary:
            build = Path(temporary)
            environment = dict(os.environ, TMPDIR=str(build), TMP=str(build), TEMP=str(build))
            binary = build / "runtime-model-adapter-contract"
            runtime_core = build / "runtime-core.o"
            result = subprocess.run(
                [cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(RUNTIME / "include"),
                 "-c", str(RUNTIME / "src/vision_runtime.c"), "-o", str(runtime_core)],
                cwd=build, env=environment, capture_output=True, text=True, timeout=60,
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            sources = (
                RUNTIME / "src/vision_models.cpp",
                FIXTURES / "runtime_model_adapter_contract.cpp",
            )
            result = subprocess.run(
                [
                    cxx,
                    "-std=c++17",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-DCONFIG_ESP_VISION_LIBS_IMAGE=1",
                    "-DCONFIG_ESP_VISION_LIBS_ESPDL=1",
                    "-DCONFIG_ESP_VISION_LIBS_TFLITE=1",
                    "-DCONFIG_ESP_VISION_LIBS_TRACKING=1",
                    "-I",
                    str(FIXTURES / "stubs"),
                    "-I",
                    str(RUNTIME / "include"),
                    "-I",
                    str(RUNTIME / "src"),
                    "-I",
                    str(RUNTIME_STUBS),
                    "-I",
                    str(ROOT / "components/esp_vision_libs/include"),
                    *(str(source) for source in sources),
                    str(runtime_core),
                    "-o",
                    str(binary),
                ],
                cwd=build,
                env=environment,
                capture_output=True,
                text=True,
                timeout=60,
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run(
                [str(binary)], cwd=build, env=environment, capture_output=True, text=True, timeout=20
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("ESP-VISION Runtime model adapter contract: PASS", result.stdout)


if __name__ == "__main__":
    unittest.main()
