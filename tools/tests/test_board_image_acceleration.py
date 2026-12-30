# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check board-level image acceleration selections and portable defaults."""

import re
import subprocess
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
RISCV = frozenset({"RGB565_PIE", "CONVERSION_PIE", "MEDIAN_PIE", "MORPHOLOGY_PIE"})
S31_DRAW = frozenset({"DRAW_FILL_PIE", "DRAW_COMPOSITE_PIE"})
S3 = frozenset({"S3_BITWISE_PIE", "S3_INVERT_PIE", "S3_PIXEL_PIE", "S3_MEDIAN_PIE", "S3_MORPHOLOGY_PIE"})
EXPECTED = {
    "ESP32_P4X_EYE": RISCV | {"DRAW_FILL_PIE"},
    "ESP32_S31_MOSAICO": RISCV | S31_DRAW,
    "ESP32_S3_EYE": S3,
    "ESP32_S3_DEVKITC_UVC": S3,
}


class BoardImageAccelerationTests(unittest.TestCase):
    def test_board_defaults_select_only_reviewed_accelerators(self):
        choices = {}
        for path in sorted((ROOT / "boards").glob("*/port/sdkconfig.*")):
            enabled = set(re.findall(r"^CONFIG_ESP_VISION_LIBS_([A-Z0-9_]+_PIE)=y$", path.read_text(), re.M))
            if enabled:
                choices.setdefault(path.parent.parent.name, set()).update(enabled)
        self.assertEqual(choices, EXPECTED)

    def test_devkitc_uvc_cache_and_heap_defaults(self):
        port = ROOT / "boards/ESP32_S3_DEVKITC_UVC/port"
        self.assertIn("CONFIG_ESP32S3_INSTRUCTION_CACHE_32KB=y", (port / "sdkconfig.devkitc_uvc").read_text().splitlines())
        for available, kib in ((0, 64), (1, 112)):
            with self.subTest(psram=available):
                subprocess.run(
                    ["cc", "-std=c11", "-fsyntax-only", "-x", "c", "-I", str(port), "-"],
                    input=(
                        f"#define esp_psram_is_initialized() {available}\n"
                        '#include "mpconfigboard.h"\n'
                        '_Static_assert(ESP_VISION_GC_SMALL_FRAMES, "small frames");\n'
                        '_Static_assert(ESP_VISION_GC_BULK_TAILS, "bulk GC sweep");\n'
                        f'_Static_assert(MICROPY_GC_INITIAL_HEAP_SIZE == {kib} * 1024, "initial heap");\n'
                    ),
                    text=True,
                    check=True,
                )

    def test_component_draw_defaults_are_specific_to_dual_core_s31(self):
        kconfig = (ROOT / "components/esp_vision_libs/Kconfig").read_text()
        for option in sorted(RISCV | S3 | S31_DRAW):
            with self.subTest(option=option):
                entry = re.search(
                    rf"^config ESP_VISION_LIBS_{option}\n(.*?)(?=^config |\Z)",
                    kconfig,
                    re.M | re.S,
                )
                self.assertIsNotNone(entry)
                body = entry.group(1)
                defaults = re.findall(r"(?m)^\s+default (.+)$", body)
                if option in S31_DRAW:
                    self.assertEqual(defaults, ["y if IDF_TARGET_ESP32S31", "n"])
                    self.assertIn("IDF_TARGET_ESP32S31 && !FREERTOS_UNICORE", body)
                    self.assertIn("ESP_VISION_LIBS_IMAGE && SOC_CPU_HAS_PIE", body)
                else:
                    self.assertEqual(defaults, ["n"])

    def test_image_example_profiles(self):
        example = ROOT / "components/esp_vision_libs/examples/image_processing"
        for target, required in (("p4", EXPECTED["ESP32_P4X_EYE"]), ("s31", EXPECTED["ESP32_S31_MOSAICO"]), ("s3", S3)):
            with self.subTest(target=target):
                defaults = (example / f"sdkconfig.{target}-vector").read_text().splitlines()
                for option in required:
                    self.assertIn(f"CONFIG_ESP_VISION_LIBS_{option}=y", defaults)
                if target == "s31":
                    self.assertIn("CONFIG_ESP_MAIN_TASK_AFFINITY_CPU1=y", defaults)
