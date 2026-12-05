# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise production tracker ownership with small graph/algorithm substitutes."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
LIBS = ROOT / "components/esp_vision_libs"
FIXTURES = ROOT / "tools/tests/vision_libs_s2"
PORT = ROOT / "tools/tests/vision_libs"


class EspVisionLibsTrackerTests(unittest.TestCase):
    def test_three_assets_and_failure_cleanup(self):
        cc, cxx = shutil.which("cc"), shutil.which("c++")
        if not cc or not cxx:
            self.skipTest("C and C++ compilers required")
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-tracker-tests"))
        work.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="tracker-", dir=work) as temporary:
            build = Path(temporary)
            environment = dict(os.environ, TMPDIR=temporary, TMP=temporary, TEMP=temporary,
                               ASAN_OPTIONS="detect_leaks=1", UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")
            def command(args):
                result = subprocess.run(args, cwd=build, env=environment, capture_output=True, text=True, timeout=90)
                self.assertEqual(result.returncode, 0, f"{args}\n{result.stdout}\n{result.stderr}")
                return result.stdout

            (build / "sdkconfig.h").touch()
            tracker = build / "tracker.cpp"
            tracker.write_bytes((LIBS / "src/backends/esp_dl/tracking/tracker.cpp").read_bytes())
            includes = [FIXTURES / "tracker_stubs", build, LIBS / "include", LIBS / "src/model",
                        LIBS / "src/task", LIBS / "src/image", LIBS / "src", LIBS / "src/port", PORT]
            flags = ["-O1", "-g", "-Wall", "-Wextra", "-Werror", "-ffunction-sections", "-fdata-sections",
                     "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-pie",
                     "-DCONFIG_ESP_VISION_LIBS_IMAGE=1", "-DCONFIG_ESP_VISION_LIBS_ESPDL=1",
                     "-DCONFIG_ESP_VISION_LIBS_TRACKING=1"]
            flags += [item for path in includes for item in ("-I", str(path))]
            objects = []
            for source in (LIBS / "src/context.c", PORT / "host_port.c"):
                obj = build / (source.stem + ".o")
                command([cc, "-std=gnu11", *flags, "-c", str(source), "-o", str(obj)])
                objects.append(str(obj))
            binary = build / "tracker_contract"
            command([cxx, "-std=c++17", *flags, "-no-pie", str(tracker), str(LIBS / "src/task/tracking.cpp"),
                     str(LIBS / "src/model/model.cpp"),
                     str(FIXTURES / "tracker_assets_contract.cpp"), *objects,
                     "-Wl,--gc-sections", "-pthread", "-o", str(binary)])
            self.assertIn("TRACKER_ASSETS_PASS", command([str(binary)]))

    def test_task_compiles_without_backend_headers(self):
        cxx = shutil.which("c++")
        if not cxx:
            self.skipTest("C++ compiler required")
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-tracker-tests"))
        work.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="tracker-boundary-", dir=work) as temporary:
            flags = ["-std=c++17", "-Wall", "-Wextra", "-Werror", "-DCONFIG_ESP_VISION_LIBS_IMAGE=1",
                     "-DCONFIG_ESP_VISION_LIBS_ESPDL=1", "-DCONFIG_ESP_VISION_LIBS_TRACKING=1"]
            includes = [LIBS / "include", LIBS / "src/model", LIBS / "src/task",
                        LIBS / "src/image", LIBS / "src", LIBS / "src/port"]
            flags += [item for path in includes for item in ("-I", str(path))]
            result = subprocess.run([cxx, *flags, "-c", str(LIBS / "src/task/tracking.cpp"),
                                     "-o", str(Path(temporary) / "tracking.o")],
                                    env=dict(os.environ, TMPDIR=temporary, TMP=temporary, TEMP=temporary),
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == "__main__":
    unittest.main()
