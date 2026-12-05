# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Independent pixel, failure and memory checks for native drawing paths."""
import unittest
import test_esp_vision_libs_s2 as image_tests


class DrawBufferTests(unittest.TestCase):
    setUpClass = classmethod(image_tests.EspVisionLibsImageTests.setUpClass.__func__)
    command = classmethod(image_tests.EspVisionLibsImageTests.command.__func__)

    def test_draw_pixels_and_failed_call_atomicity(self):
        binary = self.build / "draw_buffers_contract"
        self.command([self.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                      *self.sanitizers, *self.definitions, *self.includes,
                      str(image_tests.FIXTURES / "draw_buffers_contract.c"),
                      *map(str, self.objects), "-pthread", "-Wl,--gc-sections", "-lm", "-o", str(binary)])
        output = self.command([str(binary)])
        self.assertIn("VISION_LIBS_DRAW_BUFFERS_PASS", output)
        print(output, end="")


class DrawBufferSanitizerTests(DrawBufferTests):
    with_sanitizers = True


if __name__ == "__main__":
    unittest.main()
