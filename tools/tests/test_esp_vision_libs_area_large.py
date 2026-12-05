# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise integer AREA sums beyond the 32-bit range."""
import unittest

from tools.tests import test_esp_vision_libs_s2 as fixtures


class LargeAreaTests(fixtures.EspVisionLibsImageTests):
    def test_large_grayscale_average(self):
        binary = self.build / "area_large_contract"
        self.command([self.cc, "-std=c11", self.optimization, "-Wall", "-Wextra", "-Werror",
                      "-pedantic-errors", *self.includes, *self.definitions, *self.sanitizers,
                      str(fixtures.FIXTURES / "area_large_contract.c"), *map(str, self.objects),
                      "-pthread", "-Wl,--gc-sections", "-lm", "-o", str(binary)])
        self.assertIn("VISION_LIBS_AREA_LARGE_PASS", self.command([str(binary)]))


if __name__ == "__main__":
    unittest.main()
