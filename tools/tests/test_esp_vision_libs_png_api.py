# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Test PNG through the public codec API with the native image component."""
import unittest

from tools.tests import test_esp_vision_libs_s2 as s2
from tools.tests.test_esp_vision_libs_png_decode import expected, make_png


class EspVisionLibsPngApiTests(s2.EspVisionLibsImageTests):
    with_png = True

    def test_png_api_priority_capacity_and_context_lock(self):
        image = self.build / "input.png"
        image.write_bytes(make_png(6, 16, 13, 11, True))
        binary = self.build / "png-api"
        self.command([self.cc, "-std=c11", "-O2", *self.definitions, *self.includes,
                      str(s2.FIXTURES / "png_api_contract.c"), *map(str, self.objects),
                      *map(str, self.extra_libraries), "-pthread", "-Wl,--gc-sections", "-lm", "-o", str(binary)])
        import subprocess
        result = subprocess.run([str(binary), str(image)], cwd=self.build, env=self.environment,
                                capture_output=True, check=True, timeout=30)
        self.assertEqual(result.stdout, expected(6, 16, 13, 11, False))


def load_tests(loader, tests, pattern):
    return unittest.TestSuite([EspVisionLibsPngApiTests("test_png_api_priority_capacity_and_context_lock")])
