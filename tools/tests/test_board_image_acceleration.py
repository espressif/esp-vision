# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check board-level image acceleration selections and portable defaults."""

import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
RISCV = frozenset({"RGB565_PIE", "CONVERSION_PIE", "MEDIAN_PIE", "MORPHOLOGY_PIE"})
S3 = frozenset({"S3_BITWISE_PIE", "S3_INVERT_PIE", "S3_PIXEL_PIE", "S3_MEDIAN_PIE", "S3_MORPHOLOGY_PIE"})
EXPECTED = {
    "ESP32_P4X_EYE": RISCV | {"DRAW_FILL_PIE"},
    "ESP32_S31_MOSAICO": RISCV,
    "ESP32_S3_EYE": S3,
}


class BoardImageAccelerationTests(unittest.TestCase):
    def test_board_defaults_select_only_reviewed_accelerators(self):
        choices = {}
        for path in sorted((ROOT / "boards").glob("*/port/sdkconfig.*")):
            enabled = set(re.findall(r"^CONFIG_ESP_VISION_LIBS_([A-Z0-9_]+_PIE)=y$", path.read_text(), re.M))
            if enabled:
                choices.setdefault(path.parent.parent.name, set()).update(enabled)
        self.assertEqual(choices, EXPECTED)

    def test_board_acceleration_leaves_component_defaults_opt_in(self):
        kconfig = (ROOT / "components/esp_vision_libs/Kconfig").read_text()
        for option in sorted(RISCV | S3 | {"DRAW_FILL_PIE"}):
            with self.subTest(option=option):
                entry = re.search(
                    rf"^config ESP_VISION_LIBS_{option}\n(.*?)(?=^config |\Z)",
                    kconfig,
                    re.M | re.S,
                )
                self.assertIsNotNone(entry)
                self.assertRegex(entry.group(1), r"(?m)^\s+default n$")

    def test_image_example_profiles(self):
        example = ROOT / "components/esp_vision_libs/examples/image_processing"
        for target, required in (("p4", EXPECTED["ESP32_P4X_EYE"]), ("s31", RISCV), ("s3", S3)):
            with self.subTest(target=target):
                defaults = (example / f"sdkconfig.{target}-vector").read_text().splitlines()
                for option in required:
                    self.assertIn(f"CONFIG_ESP_VISION_LIBS_{option}=y", defaults)
                if target == "s31":
                    self.assertIn("CONFIG_ESP_MAIN_TASK_AFFINITY_CPU1=y", defaults)
