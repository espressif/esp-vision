# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Independent pixel, failure and memory checks for native drawing paths."""
import unittest
import test_esp_vision_libs_s2 as image_tests


class DrawBufferTests(unittest.TestCase):
    setUpClass = classmethod(image_tests.EspVisionLibsImageTests.setUpClass.__func__)
    command = classmethod(image_tests.EspVisionLibsImageTests.command.__func__)

    def test_s31_gray_mask(self):
        binary = self.build / "s31_gray_mask"
        self.command([self.cc, "-std=gnu11", self.optimization, "-Wall", "-Wextra", "-Werror",
                      "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                      *self.sanitizers, *self.definitions, "-DCONFIG_IDF_TARGET_ESP32S31=1",
                      *self.includes, str(image_tests.FIXTURES / "s31_gray_mask.c"), "-lm", "-o", str(binary)])
        self.command([str(binary)])

    def test_p4_fill_spans(self):
        # Build just the drawing translation unit with a checked PIE replacement.
        binary = self.build / "p4_fill_spans"
        (self.build / "sdkconfig.h").write_text("#define CONFIG_IDF_TARGET_ESP32P4 1\n")
        manifest = (self.installed / "src/image/image.cmake").read_text()
        forced = self.installed / image_tests.cmake_list(manifest, "EVL_IMAGE_FORCE_INCLUDE")[0]
        self.command([self.cc, "-std=gnu11", self.optimization, "-Wall", "-Wextra", "-Werror",
                      "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                      *self.sanitizers, *self.definitions, "-DESP_VISION_LIBS_RISCV_PIE_DRAW_FILL=1",
                      "-I", str(self.build), *self.includes, "-include", str(forced),
                      str(image_tests.FIXTURES / "p4_fill_spans.c"), "-lm", "-o", str(binary)])
        self.command([str(binary)])

    def test_p4_threshold_spans(self):
        binary = self.build / "p4_threshold_spans"
        public = self.installed / "src/image/image_pointwise.c"
        dependencies = [str(obj) for obj in self.objects if obj != self.object_by_source[public]]
        self.command([self.cc, "-std=gnu11", self.optimization, "-Wall", "-Wextra", "-Werror",
                      "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                      *self.sanitizers, *self.definitions, "-DESP_VISION_LIBS_RISCV_PIE_THRESHOLD=1",
                      "-DCONFIG_IDF_TARGET_ESP32P4=1", *self.includes,
                      str(public), str(image_tests.FIXTURES / "p4_threshold_spans.c"),
                      *dependencies, "-pthread", "-lm", "-o", str(binary)])
        self.command([str(binary)])

    def test_s31_threshold_pack(self):
        binary = self.build / "s31_threshold_pack"
        public = self.installed / "src/image/image_pointwise.c"
        dependencies = [str(obj) for obj in self.objects if obj != self.object_by_source[public]]
        self.command([self.cc, "-std=gnu11", self.optimization, "-Wall", "-Wextra", "-Werror",
                      "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                      *self.sanitizers, *self.definitions, "-DESP_VISION_LIBS_RISCV_PIE_THRESHOLD=1",
                      "-DESP_VISION_LIBS_RISCV_PIE_THRESHOLD_INPLACE=1", "-DCONFIG_IDF_TARGET_ESP32S31=1", *self.includes,
                      str(public), str(image_tests.FIXTURES / "s31_threshold_pack.c"),
                      *dependencies, "-pthread", "-lm", "-o", str(binary)])
        self.command([str(binary)])

    def test_s3_yuv_gray_spans(self):
        binary = self.build / "s3_yuv_gray"
        public = self.installed / "src/image/image_transform.c"
        dependencies = [str(obj) for obj in self.objects if obj != self.object_by_source[public]]
        self.command([self.cc, "-std=gnu11", self.optimization, "-Wall", "-Wextra", "-Werror",
                      "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                      *self.sanitizers, *self.definitions, "-DESP_VISION_LIBS_XTENSA_PIE_PIXEL=1",
                      *self.includes, str(public), str(image_tests.FIXTURES / "s3_yuv_gray.c"),
                      *dependencies, "-pthread", "-lm", "-o", str(binary)])
        self.command([str(binary)])

    def test_s31_conversion_spans(self):
        self.check_conversion_spans("ESP32S31")

    def test_p4_conversion_spans(self):
        self.check_conversion_spans("ESP32P4")

    def check_conversion_spans(self, target):
        binary = self.build / f"{target}_conversion"
        public = self.installed / "src/image/image_transform.c"
        selector = self.installed / "src/backends/riscv_pie/conversion.c"
        dependencies = [str(obj) for obj in self.objects if obj != self.object_by_source[public]]
        self.command([self.cc, "-std=gnu11", self.optimization, "-Wall", "-Wextra", "-Werror",
                      "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                      *self.sanitizers, *self.definitions, "-DESP_VISION_LIBS_RISCV_PIE_CONVERSION=1",
                      f"-DCONFIG_IDF_TARGET_{target}=1", "-Devl_port_now_us=test_conversion_clock",
                      "-Devl_port_yield=test_conversion_yield", *self.includes, str(public), str(selector),
                      str(image_tests.FIXTURES / "pie_conversion.c"),
                      *dependencies, "-pthread", "-lm", "-o", str(binary)])
        self.command([str(binary)])

    def test_s31_draw_spans(self):
        binary = self.build / "s31_draw_spans"
        public = self.installed / "src/image/image_math.c"
        dependencies = [str(obj) for obj in self.objects if obj != self.object_by_source[public]]
        self.command([self.cc, "-std=gnu11", self.optimization, "-Wall", "-Wextra", "-Werror",
                      "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                      *self.sanitizers, *self.definitions, "-DCONFIG_IDF_TARGET_ESP32S31=1",
                      "-DESP_VISION_LIBS_RISCV_PIE_DRAW_COMPOSITE=1", *self.includes,
                      str(public), str(image_tests.FIXTURES / "s31_draw_spans.c"),
                      *dependencies, "-pthread", "-lm", "-o", str(binary)])
        self.command([str(binary)])

    def test_p4_direct_fallback(self):
        binary = self.build / "p4_direct_fill"
        (self.build / "sdkconfig.h").write_text("#define CONFIG_IDF_TARGET_ESP32P4 1\n")
        public = self.installed / "src/image/image_drawing.c"
        dependencies = [str(obj) for obj in self.objects if obj != self.object_by_source[public]]
        self.command([self.cc, "-std=gnu11", self.optimization, "-Wall", "-Wextra", "-Werror",
                      "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                      *self.sanitizers, *self.definitions, "-DESP_VISION_LIBS_USE_PPA_FILL=1",
                      "-I", str(self.build), "-I", str(self.installed / "src/backends/ppa"), *self.includes,
                      str(public), str(image_tests.FIXTURES / "p4_direct_fill.c"),
                      *dependencies, "-pthread", "-lm", "-o", str(binary)])
        self.command([str(binary)])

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
