# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise borrowed imlib pixels and the staged layout fallback."""
import unittest
import test_esp_vision_libs_s2 as image_tests


class ImageBorrowTests(unittest.TestCase):
    setUpClass = classmethod(image_tests.EspVisionLibsImageTests.setUpClass.__func__)
    command = classmethod(image_tests.EspVisionLibsImageTests.command.__func__)

    def test_borrowed_pixels(self):
        binary = self.build / "image_borrow_contract"
        self.command([self.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                      *self.sanitizers, *self.definitions, *self.includes,
                      str(image_tests.FIXTURES / "image_borrow_contract.c"),
                      *map(str, self.objects), "-pthread", "-Wl,--gc-sections", "-lm", "-o", str(binary)])
        output = self.command([str(binary)])
        self.assertIn("IMAGE_BORROW_PASS", output)
        print(output, end="")


class ImageBorrowSanitizerTests(ImageBorrowTests):
    with_sanitizers = True
