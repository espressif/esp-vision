# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Compile the production LCD display adapter and media executor on a host port."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / "tools/tests/display_media"
MEDIA_SOURCE = ROOT / "platform/display_media.c"
DISPLAY_SOURCE = ROOT / "platform/display.c"


def work_root():
    configured = os.environ.get("ESP_VISION_MEDIA_WORK_DIR") or os.environ.get("ESP_VISION_WORK_DIR")
    return Path(configured) if configured else ROOT.parent / ".esp-vision/media-tests"


class DisplayMediaAdapterTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cc = shutil.which("cc")
        if not cls.cc:
            raise unittest.SkipTest("host C compiler required")
        workspace = work_root()
        workspace.mkdir(parents=True, exist_ok=True)
        cls.temporary = tempfile.TemporaryDirectory(prefix="display-media-adapter-", dir=workspace)
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.build = Path(cls.temporary.name)
        cls.environment = dict(os.environ, TMPDIR=str(cls.build), TMP=str(cls.build), TEMP=str(cls.build))
        media_stubs = TESTS / "stubs"
        display_stubs = TESTS / "display_stubs"
        include_dirs = (
            display_stubs, media_stubs, ROOT / "platform", TESTS,
            ROOT / "components/esp_vision_libs/include",
        )
        includes = [item for directory in include_dirs for item in ("-I", str(directory))]
        definitions = ["-DCONFIG_ESP_VISION_LIBS_IMAGE=1", "-DCONFIG_ESP_VISION_LIBS_CODEC=1"]
        sanitizer_flags = (
            ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
            if os.environ.get("ESP_VISION_MEDIA_SANITIZE") == "1"
            else []
        )
        cls.binary = cls.build / "display-media-adapter-contract"
        objects = []
        sources = (MEDIA_SOURCE, DISPLAY_SOURCE, TESTS / "host_runtime.c",
                   TESTS / "display_adapter_contract.c")
        for index, source in enumerate(sources):
            object_file = cls.build / f"adapter-{index}.o"
            command = [
                cls.cc,
                "-std=gnu11",
                "-O1",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-type-limits",
                "-ffunction-sections",
                "-fdata-sections",
                "-pthread",
                *sanitizer_flags,
                *definitions,
                *includes,
                "-c",
                str(source),
                "-o",
                str(object_file),
            ]
            cls.command(command)
            objects.append(object_file)
        cls.command(
            [
                cls.cc,
                *(str(item) for item in objects),
                "-pthread",
                *sanitizer_flags,
                "-Wl,--gc-sections",
                "-Wl,--wrap=calloc",
                "-lm",
                "-o",
                str(cls.binary),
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
            timeout=30,
        )
        if result.returncode:
            raise AssertionError("Command failed: " + " ".join(map(str, args)) + "\n" + result.stdout + result.stderr)
        return result.stdout

    def test_real_display_adapter_failure_ownership_and_teardown(self):
        output = self.command([str(self.binary)])
        self.assertIn("ESP_VISION_DISPLAY_MEDIA_ADAPTER_PASS", output)


if __name__ == "__main__":
    unittest.main()
