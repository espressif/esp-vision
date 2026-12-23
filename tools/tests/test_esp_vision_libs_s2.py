# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Build installed native image sources and execute independent public C fixtures."""
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = ROOT / "tools/tests/vision_libs_s2"
HOST_PORT = ROOT / "tools/tests/vision_libs"


def cmake_list(content, name):
    match = re.search(r"set\(" + re.escape(name) + r"\s+(.*?)\)", content, re.S)
    if not match:
        raise AssertionError(f"Missing source manifest list {name}")
    return re.sub(r"#[^\n]*", "", match.group(1)).replace('\\"', '"').split()


class EspVisionLibsImageTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cc = shutil.which("cc")
        cls.nm = shutil.which("nm")
        if not cls.cc or not cls.nm:
            raise unittest.SkipTest("C compiler and nm required")
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-s2-tests"))
        work.mkdir(parents=True, exist_ok=True)
        if os.environ.get("ESP_VISION_LIBS_KEEP_TEST_BUILD") == "1":
            cls.build = Path(tempfile.mkdtemp(prefix="image-", dir=work))
        else:
            cls.temporary = tempfile.TemporaryDirectory(prefix="image-", dir=work)
            cls.addClassCleanup(cls.temporary.cleanup)
            cls.build = Path(cls.temporary.name)
        cls.environment = dict(os.environ, TMPDIR=str(cls.build), TMP=str(cls.build), TEMP=str(cls.build))
        cls.installed = cls.build / "installed/esp_vision_libs"
        shutil.copytree(ROOT / "components/esp_vision_libs", cls.installed, symlinks=True, ignore=shutil.ignore_patterns(".git"))
        manifest = (cls.installed / "src/image/image.cmake").read_text()
        sources = sorted((cls.installed / "src").glob("*.c"))
        sources.append(cls.installed / "src/backends/imlib/port/imlib_scope.c")
        groups = ("IMAGE", "FEATURES", "CODEC")
        image_sources = [cls.installed / source for group in groups
                         for source in cmake_list(manifest, f"EVL_{group}_SOURCES")]
        sources += image_sources
        if getattr(cls, "with_png", False):
            sources += [cls.installed / "src/backends/png" / name for name in
                        ("png_decode.c", "png_preflight.c", "png_stream.c")]
        sources += [HOST_PORT / "host_port.c"]
        include_dirs = [cls.installed / "include", cls.installed / "src",
                        cls.installed / "src/port", cls.installed / "src/image", HOST_PORT, FIXTURES]
        include_dirs += [cls.installed / path for path in cmake_list(manifest, "EVL_IMAGE_INCLUDE_DIRS")]
        if getattr(cls, "with_png", False):
            include_dirs.append(cls.installed / "src/backends/png")
            include_dirs += [Path(p) for p in os.environ.get("EVL_PNG_TEST_INCLUDES", "").split(os.pathsep) if p]
        cls.includes = [item for path in include_dirs for item in ("-I", str(path))]
        cls.definitions = [f"-DCONFIG_ESP_VISION_LIBS_{group}=1" for group in groups]
        cls.definitions.append("-DEVL_FEATURE_TEST_HOOKS=1")
        if getattr(cls, "with_png", False):
            cls.definitions.append("-DCONFIG_ESP_VISION_LIBS_PNG_DECODE=1")
        if getattr(cls, "with_barcode", False):
            cls.definitions.extend(["-DCONFIG_ESP_VISION_LIBS_BARCODE=1", "-DEVL_BARCODE_TEST_HOOKS=1"])
        cls.definitions += ["-D" + value for value in cmake_list(manifest, "EVL_IMAGE_DEFINITIONS")]
        force_include = cls.installed / cmake_list(manifest, "EVL_IMAGE_FORCE_INCLUDE")[0]
        cls.sanitizers = (["-fsanitize=address,undefined,float-cast-overflow", "-fno-omit-frame-pointer"]
                          if getattr(cls, "with_sanitizers", False) else [])
        if cls.sanitizers:
            cls.environment.update(ASAN_OPTIONS="detect_leaks=1:allocator_may_return_null=1",
                                   UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")
        cls.optimization = "-O1" if cls.sanitizers else "-O2"
        cls.objects = []
        cls.object_by_source = {}
        for i, source in enumerate(dict.fromkeys(sources)):
            obj = cls.build / f"source-{i}.o"
            warnings = [] if "third_party" in source.parts else ["-Wall", "-Wextra", "-Werror"]
            forced = ["-include", str(force_include)] if source in image_sources else []
            cls.command([cls.cc, "-std=gnu11", cls.optimization, "-ffunction-sections", "-fdata-sections",
                         "-pthread", *cls.sanitizers, *forced, *warnings, *cls.definitions, *cls.includes,
                         "-MMD", "-MF", str(obj.with_suffix(".d")), "-c", str(source), "-o", str(obj)])
            cls.objects.append(obj)
            cls.object_by_source[source] = obj
        cls.linker = cls.cc
        cls.extra_libraries = []
        if getattr(cls, "with_png", False):
            cls.extra_libraries += os.environ.get("EVL_PNG_TEST_LIBRARIES", "-lpng:-lz").split(os.pathsep)
        if getattr(cls, "with_barcode", False):
            cls.linker = shutil.which("c++")
            cmake = shutil.which("cmake")
            if not cls.linker or not cmake:
                raise unittest.SkipTest("C++ and CMake required for ZXing")
            zxing = cls.installed / "src/backends/zxing/third_party/zxing-cpp"
            zxing_build = cls.build / "zxing-build"
            zxing_project = cls.build / "zxing-project"
            zxing_project.mkdir()
            (zxing_project / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.16)\nproject(libs_barcode CXX)\n'
                f'include("{cls.installed}/cmake/barcode.cmake")\n'
                f'evl_configure_barcode("{cls.installed}")\n')
            cls.command([cmake, "-S", str(zxing_project), "-B", str(zxing_build)])
            cls.command([cmake, "--build", str(zxing_build), "--target", "ZXing", "--parallel", "4"])
            for index, source in enumerate(("src/task/barcode.cpp", "src/backends/zxing/barcode.cpp")):
                obj = cls.build / f"barcode-{index}.o"
                cls.command([cls.linker, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                             "-ffunction-sections", "-fdata-sections", *cls.definitions, *cls.includes,
                             "-I", str(cls.installed / "src/task"),
                             "-I", str(zxing / "core/src"), "-I", str(zxing_build / "zxing-core"),
                             "-c", str(cls.installed / source), "-o", str(obj)])
                cls.objects.append(obj)
            cls.extra_libraries.append(zxing_build / "zxing-core/libZXing.a")
        cls.contracts = []
        contracts = ["image_contract.c", "feature_contract.c", "allocation_contract.c",
                     "geometry_contract.c", "native_runtime_contract.c"]
        if getattr(cls, "with_barcode", False):
            contracts.append("barcode_contract.c")
        if getattr(cls, "with_device_budgets", False):
            (cls.build / "sdkconfig.h").touch()
        for source in contracts:
            obj = cls.build / (source + ".o")
            fixture_definitions = (["-DESP_PLATFORM=1", "-I", str(cls.build)] if getattr(cls, "with_device_budgets", False)
                                   and source in ("image_contract.c", "feature_contract.c", "geometry_contract.c") else [])
            cls.command([cls.cc, "-std=c11", cls.optimization, "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                         "-ffunction-sections", "-fdata-sections", *fixture_definitions, *cls.definitions, *cls.sanitizers, *cls.includes,
                         "-c", str(FIXTURES / source), "-o", str(obj)])
            cls.contracts.append(obj)

    @classmethod
    def command(cls, args):
        result = subprocess.run(args, cwd=cls.build, env=cls.environment,
                                capture_output=True, text=True, timeout=120)
        if result.returncode:
            raise AssertionError("Command failed: " + " ".join(map(str, args)) + "\n" + result.stdout + result.stderr)
        return result.stdout

    def run_fixture(self, function, marker):
        main = self.build / (function + ".c")
        main.write_text('#include "image_contract.h"\nint main(void) { return ' + function + '(); }\n')
        binary = self.build / function
        main_object = self.build / (function + ".o")
        self.command([self.cc, "-std=c11", *self.includes, "-c", str(main), "-o", str(main_object)])
        self.command([self.linker, str(main_object), *map(str, self.contracts),
                      *map(str, self.objects), *map(str, self.extra_libraries), *self.sanitizers, "-pthread", "-Wl,--gc-sections", "-Wl,--wrap=evl_port_now_us", "-Wl,--wrap=evl_port_yield", "-lm", "-o", str(binary)])
        output = self.command([str(binary)])
        self.assertIn(marker, output)

    def test_native_poll_timing_and_exhausted_psram_policy(self):
        self.run_fixture("vision_libs_s2_native_runtime_contract", "VISION_LIBS_S2_NATIVE_RUNTIME_PASS")

    def test_native_pixels_and_phase_aware_crop(self):
        self.run_fixture("vision_libs_s2_pixel_contract", "VISION_LIBS_S2_PIXEL_PASS")

    def test_pixel_layout_crop_resize_and_transform(self):
        self.run_fixture("vision_libs_s2_image_contract", "VISION_LIBS_S2_IMAGE_PASS")

    def test_filter_numeric_results_roi_and_in_place(self):
        self.run_fixture("vision_libs_s2_filter_contract", "VISION_LIBS_S2_FILTER_PASS")

    def test_threshold_packs_bitmap_in_place(self):
        self.run_fixture("vision_libs_s2_threshold_pack_contract", "VISION_LIBS_S2_THRESHOLD_PACK_PASS")

    def test_math_truth_tables_and_saturation(self):
        self.run_fixture("vision_libs_s2_math_contract", "VISION_LIBS_S2_MATH_PASS")

    def test_bitwise_accelerator_span_layout(self):
        binary = self.build / "bitwise_layout"
        self.command([self.linker, "-std=c11", "-Wall", "-Wextra", "-Werror", *self.includes,
                      str(FIXTURES / "bitwise_layout.c"), *map(str, self.objects),
                      "-pthread", "-Wl,--gc-sections", "-lm", "-o", str(binary)])
        self.command([str(binary)])

    def test_drawing_exact_pixels(self):
        self.run_fixture("vision_libs_s2_draw_contract", "VISION_LIBS_S2_DRAW_PASS")

    def test_workspace_exhaustion_recovers(self):
        self.run_fixture("vision_libs_s2_workspace_contract", "VISION_LIBS_S2_WORKSPACE_PASS")

    def test_each_native_heap_failure_cleans_up(self):
        self.run_fixture("vision_libs_s2_allocation_contract", "VISION_LIBS_S2_ALLOCATION_PASS")

    def test_geometry_drawing_edges_and_regression(self):
        self.run_fixture("vision_libs_s2_geometry_contract", "VISION_LIBS_S2_GEOMETRY_PASS")

    def test_independent_qr_payload_and_capacity(self):
        self.run_fixture("vision_libs_s2_qr_contract", "VISION_LIBS_S2_QR_PASS")

    def test_positive_geometric_detectors(self):
        self.run_fixture("vision_libs_s2_detector_geometry_contract", "VISION_LIBS_S2_DETECTOR_GEOMETRY_PASS")

    def test_known_apriltag_identity_and_capacity(self):
        self.run_fixture("vision_libs_s2_apriltag_contract", "VISION_LIBS_S2_APRILTAG_PASS")

    def test_bmp_jpeg_round_trip_and_truncation(self):
        self.run_fixture("vision_libs_s2_codec_extended_contract", "VISION_LIBS_S2_CODEC_EXTENDED_PASS")

    def test_rgb888_palette_alpha_preserves_untouched_bytes(self):
        self.run_fixture("vision_libs_s2_rgb888_draw_contract", "VISION_LIBS_S2_RGB888_DRAW_PASS")

    def test_threshold_counts_preserve_predicate_contributions(self):
        self.run_fixture("vision_libs_s2_threshold_count_contract", "VISION_LIBS_S2_THRESHOLD_COUNT_PASS")

    def test_histogram_values_and_capacity(self):
        self.run_fixture("vision_libs_s2_statistics_contract", "VISION_LIBS_S2_STATISTICS_PASS")

    def test_blobs_ranges_callbacks_and_template_result(self):
        self.run_fixture("vision_libs_s2_features_contract", "VISION_LIBS_S2_FEATURES_PASS")

    def test_codec_known_bytes_capacity_and_round_trip(self):
        self.run_fixture("vision_libs_s2_codec_contract", "VISION_LIBS_S2_CODEC_PASS")

    def test_compiled_native_sources_do_not_require_vm_or_runtime(self):
        forbidden = re.compile(r"(?:^|[/\\])(?:py|platform)(?:[/\\])|micropython|qstr|vision_runtime|lua\.h")
        for dependencies in self.build.glob("*.d"):
            content = dependencies.read_text().replace("\\\n", " ")
            self.assertIsNone(forbidden.search(content), content)
            for dependency in content.split(":", 1)[1].split():
                path = Path(dependency)
                if path.is_relative_to(self.installed):
                    self.assertTrue(path.resolve().is_relative_to(self.installed.resolve()), str(path))
                else:
                    self.assertTrue(path.is_relative_to(HOST_PORT) or path.is_relative_to(FIXTURES), str(path))
        undefined = self.command([self.nm, "-u", *map(str, self.objects)])
        self.assertNotRegex(undefined, r"\b(?:mp_|nlr_|qstr_|esp_vision_runtime_|lua_)[A-Za-z0-9_]*")


class EspVisionLibsDeviceBudgetTests(unittest.TestCase):
    """Execute the device-only fixture memory configuration using real host kernels."""
    with_device_budgets = True
    setUpClass = classmethod(EspVisionLibsImageTests.setUpClass.__func__)
    command = classmethod(EspVisionLibsImageTests.command.__func__)
    run_fixture = EspVisionLibsImageTests.run_fixture

    def test_device_budget_rectangle_and_geometry_positive_results(self):
        self.run_fixture("vision_libs_s2_detector_geometry_contract", "VISION_LIBS_S2_DETECTOR_GEOMETRY_PASS")

    def test_device_budget_apriltag_positive_result(self):
        self.run_fixture("vision_libs_s2_apriltag_contract", "VISION_LIBS_S2_APRILTAG_PASS")


class EspVisionLibsBarcodeTests(unittest.TestCase):
    with_barcode = True
    setUpClass = classmethod(EspVisionLibsImageTests.setUpClass.__func__)
    command = classmethod(EspVisionLibsImageTests.command.__func__)
    run_fixture = EspVisionLibsImageTests.run_fixture

    def test_ean13_and_code128_payload_capacity_alias_and_accounting(self):
        self.run_fixture("vision_libs_s2_barcode_contract", "VISION_LIBS_S2_BARCODE_PASS")


class EspVisionLibsSanitizerTests(unittest.TestCase):
    with_sanitizers = True
    setUpClass = classmethod(EspVisionLibsImageTests.setUpClass.__func__)
    command = classmethod(EspVisionLibsImageTests.command.__func__)

    def test_public_contracts_with_address_and_undefined_sanitizers(self):
        binary = self.build / "sanitized_contract"
        self.command([self.cc, "-std=c11", *self.includes, *self.sanitizers,
                      str(FIXTURES / "sanitized_driver.c"), *map(str, self.contracts),
                      *map(str, self.objects), "-pthread", "-Wl,--gc-sections", "-Wl,--wrap=evl_port_now_us", "-Wl,--wrap=evl_port_yield", "-lm", "-o", str(binary)])
        output = self.command([str(binary)])
        self.assertIn("VISION_LIBS_S2_SANITIZERS_PASS", output)


if __name__ == "__main__":
    unittest.main()
