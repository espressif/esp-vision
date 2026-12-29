# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Compile the firmware display worker against a pthread FreeRTOS/driver test port."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MEDIA_TESTS = ROOT / "tools/tests/display_media"
STUBS = MEDIA_TESTS / "stubs"
MEDIA_SOURCE = ROOT / "platform/display_media.c"
IMAGE_PIXELS = ROOT / "components/esp_vision_libs/src/image/image_pixels.c"


def media_work_root():
    configured = os.environ.get("ESP_VISION_MEDIA_WORK_DIR") or os.environ.get("ESP_VISION_WORK_DIR")
    if configured:
        return Path(configured)
    return ROOT.parent / ".esp-vision/media-tests"


class VisionMediaFramePoolTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cc = shutil.which("cc")
        if not cls.cc:
            raise unittest.SkipTest("host C compiler required")
        work = media_work_root()
        work.mkdir(parents=True, exist_ok=True)
        cls.temporary = tempfile.TemporaryDirectory(prefix="media-pool-", dir=work)
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.build = Path(cls.temporary.name)
        cls.environment = dict(os.environ, TMPDIR=str(cls.build), TMP=str(cls.build), TEMP=str(cls.build))
        cls.sanitize_flags = (
            ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
            if os.environ.get("ESP_VISION_MEDIA_SANITIZE") == "1"
            else []
        )
        include_dirs = (
            STUBS,
            MEDIA_TESTS,
            ROOT / "platform",
            ROOT / "components/esp_vision_libs/include",
            ROOT / "components/esp_vision_libs/src",
            ROOT / "components/esp_vision_libs/src/port",
            ROOT / "components/esp_vision_libs/src/image",
        )
        cls.includes = [item for directory in include_dirs for item in ("-I", str(directory))]
        cls.definitions = ["-DCONFIG_ESP_VISION_LIBS_IMAGE=1"]
        sources = (MEDIA_SOURCE, IMAGE_PIXELS, MEDIA_TESTS / "host_runtime.c", MEDIA_TESTS / "frame_pool_contract.c")
        cls.objects = []
        for index, source in enumerate(sources):
            obj = cls.build / f"media-{index}.o"
            command = [
                cls.cc,
                "-std=gnu11",
                "-O1",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-ffunction-sections",
                "-fdata-sections",
                "-pthread",
                *cls.sanitize_flags,
                *cls.definitions,
                *cls.includes,
            ]
            command += ["-c", str(source), "-o", str(obj)]
            cls.command(command)
            cls.objects.append(obj)

        cls.binary = cls.build / "frame-pool-contract"
        cls.command(
            [
                cls.cc,
                *(str(obj) for obj in cls.objects),
                "-pthread",
                *cls.sanitize_flags,
                "-Wl,--gc-sections",
                "-Wl,--wrap=calloc",
                "-lm",
                "-o",
                str(cls.binary),
            ]
        )

        executor_harness = cls.build / "executor-contract.o"
        cls.command(
            [
                cls.cc,
                "-std=gnu11",
                "-O1",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-ffunction-sections",
                "-fdata-sections",
                "-pthread",
                *cls.sanitize_flags,
                *cls.definitions,
                *cls.includes,
                "-c",
                str(MEDIA_TESTS / "executor_contract.c"),
                "-o",
                str(executor_harness),
            ]
        )
        cls.executor_binary = cls.build / "executor-contract"
        cls.command(
            [
                cls.cc,
                *(str(obj) for obj in cls.objects[1:-1]),
                str(executor_harness),
                "-pthread",
                *cls.sanitize_flags,
                "-Wl,--gc-sections",
                "-Wl,--wrap=calloc",
                "-lm",
                "-o",
                str(cls.executor_binary),
            ]
        )

    @classmethod
    def command(cls, args):
        result = subprocess.run(
            args,
            cwd=cls.build,
            env=cls.environment,
            capture_output=True,
            text=True,
            timeout=120,
        )
        if result.returncode:
            raise AssertionError("Command failed: " + " ".join(map(str, args)) + "\n" + result.stdout + result.stderr)
        return result.stdout

    def test_frame_pool_leases_layout_allocations_and_real_image_pixels(self):
        output = self.command([str(self.binary)])
        self.assertIn("ESP_VISION_DISPLAY_MEDIA_FRAME_POOL_PASS", output)

    def test_executor_quiescence_recovery_rebind_and_static_task_lifetime(self):
        output = self.command([str(self.executor_binary)])
        self.assertIn("ESP_VISION_DISPLAY_MEDIA_EXECUTOR_PASS", output)


if __name__ == "__main__":
    unittest.main()
