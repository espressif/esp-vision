# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Verify the installed native foundation against independent C contracts."""
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = ROOT / "tools/tests/vision_libs"
DECLARATION = re.compile(
    r"(esp_vision_libs_status_t|bool)\s+(esp_vision_libs_\w+)\s*\((.*?)\);", re.S
)


class EspVisionLibsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cc = shutil.which("cc")
        cls.cxx = shutil.which("c++")
        cls.nm = shutil.which("nm")
        if not all((cls.cc, cls.cxx, cls.nm)):
            raise unittest.SkipTest("C/C++ compiler and nm are required")
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-tests"))
        work.mkdir(parents=True, exist_ok=True)
        cls.directory = tempfile.TemporaryDirectory(prefix="foundation-", dir=work)
        cls.addClassCleanup(cls.directory.cleanup)
        cls.build = Path(cls.directory.name)
        cls.installed = cls.build / "installed/esp_vision_libs"
        shutil.copytree(ROOT / "components/esp_vision_libs", cls.installed,
                        symlinks=True, ignore=shutil.ignore_patterns(".git"))
        cls.environment = os.environ.copy()
        cls.environment.update({"TMPDIR": str(cls.build), "TMP": str(cls.build), "TEMP": str(cls.build)})
        cls.includes = []
        for path in (cls.installed / "include", cls.installed / "src",
                     cls.installed / "src/port", cls.installed / "src/image",
                     cls.installed / "src/backends/imlib/port", FIXTURES):
            cls.includes.extend(["-I", str(path)])
        cls.sources = sorted((cls.installed / "src").glob("*.c"))
        cls.sources.append(cls.installed / "src/backends/imlib/port/imlib_scope.c")
        cls.sources.append(FIXTURES / "host_port.c")
        cls.objects = []
        for index, source in enumerate(cls.sources):
            obj = cls.build / f"library-{index}.o"
            cls.run_command([cls.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                             "-pthread", *cls.includes, "-c", str(source), "-o", str(obj)])
            cls.objects.append(obj)

    @classmethod
    def run_command(cls, command, timeout=60):
        result = subprocess.run(command, cwd=cls.build, env=cls.environment,
                                capture_output=True, text=True, timeout=timeout)
        if result.returncode:
            raise AssertionError(f"Command failed: {' '.join(map(str, command))}\n{result.stdout}{result.stderr}")
        return result.stdout

    def link_and_run(self, fixture, marker):
        binary = self.build / fixture
        self.run_command([self.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                          "-pthread", *self.includes, str(FIXTURES / f"{fixture}.c"),
                          *map(str, self.objects), "-lm", "-o", str(binary)])
        self.assertIn(marker, self.run_command([str(binary)], timeout=20))

    def test_borrowed_image_view_contract(self):
        self.link_and_run("image_view_contract", "image view contract passed")
        binary = self.build / "image-view-cpp"
        self.run_command([self.cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                          "-pthread", *self.includes, "-x", "c++", str(FIXTURES / "image_view_contract.c"),
                          "-x", "none", *map(str, self.objects), "-lm", "-o", str(binary)])
        self.assertIn("image view contract passed", self.run_command([str(binary)]))

    def test_public_headers_standalone_and_umbrella(self):
        public = self.installed / "include"
        headers = sorted(public.rglob("*.h"))
        # Each installed header is self-contained.
        for compiler, language, standard in ((self.cc, "c", "c11"), (self.cxx, "c++", "c++17")):
            for enabled in (False, True):
                definitions = [f"-DCONFIG_ESP_VISION_LIBS_{name}=1" for name in
                               ("IMAGE", "FEATURES", "CODEC", "PNG_DECODE", "BARCODE", "ESPDL", "TFLITE", "TRACKING")] if enabled else []
                for header in headers:
                    source = self.build / ("header.cpp" if language == "c++" else "header.c")
                    source.write_text(f'#include "{header.relative_to(public)}"\nint main(void) {{ return 0; }}\n')
                    self.run_command([compiler, f"-std={standard}", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                                      *definitions, "-I", str(public), "-fsyntax-only", str(source)])

            # Header guards detect accidental inclusion even when the header gates its functions.
            groups = {
                "IMAGE_DRAW_H": [{"IMAGE"}],
                "CODEC_H": [{"CODEC"}],
                "TASK_GEOMETRY_H": [{"FEATURES"}],
                "TASK_BARCODE_H": [{"FEATURES"}, {"BARCODE"}],
                "TASK_OCR_H": [{"ESPDL"}],
                "TASK_CLASSIFICATION_H": [{"ESPDL"}, {"TFLITE"}],
                "TRACKING_H": [{"ESPDL", "TRACKING"}],
            }
            singles = ("IMAGE", "CODEC", "FEATURES", "BARCODE", "ESPDL", "TFLITE", "TRACKING")
            for capabilities in [(), *((name,) for name in singles), ("ESPDL", "TRACKING")]:
                with self.subTest(language=language, capabilities=capabilities):
                    source.write_text('#include "esp_vision_libs.h"\n')
                    defines = [f"-DCONFIG_ESP_VISION_LIBS_{name}=1" for name in capabilities]
                    output = self.run_command([compiler, f"-std={standard}", *defines, "-I", str(public),
                                               "-dM", "-E", str(source)])
                    macros = set(re.findall(r"^#define (ESP_VISION_LIBS_\w+)\b", output, re.M))
                    self.assertIn("ESP_VISION_LIBS_CORE_CONTEXT_H", macros)
                    self.assertIn("ESP_VISION_LIBS_CORE_TYPES_H", macros)
                    for guard, alternatives in groups.items():
                        expected = any(required.issubset(capabilities) for required in alternatives)
                        self.assertEqual(f"ESP_VISION_LIBS_{guard}" in macros, expected, guard)

    def test_shared_type_abi(self):
        source = self.build / "shared-abi.c"
        source.write_text("""#include "esp_vision_libs.h"
#include <stddef.h>
struct old_view { const void *data; size_t size_bytes; uint32_t width, height; size_t stride_bytes; esp_vision_libs_pixel_format_t format; };
struct old_buffer { void *data; size_t capacity_bytes; uint32_t width, height; size_t stride_bytes; esp_vision_libs_pixel_format_t format; };
#define CHECK(t, old, field) static_assert(offsetof(t, field) == offsetof(struct old, field), #field)
#ifdef __cplusplus
#define static_assert static_assert
#else
#define static_assert _Static_assert
#endif
static_assert(sizeof(esp_vision_libs_image_view_t) == sizeof(struct old_view), "view size");
static_assert(sizeof(esp_vision_libs_image_buffer_t) == sizeof(struct old_buffer), "buffer size");
CHECK(esp_vision_libs_image_view_t, old_view, data);
CHECK(esp_vision_libs_image_view_t, old_view, size_bytes);
CHECK(esp_vision_libs_image_view_t, old_view, width);
CHECK(esp_vision_libs_image_view_t, old_view, height);
CHECK(esp_vision_libs_image_view_t, old_view, stride_bytes);
CHECK(esp_vision_libs_image_view_t, old_view, format);
CHECK(esp_vision_libs_image_buffer_t, old_buffer, data);
CHECK(esp_vision_libs_image_buffer_t, old_buffer, capacity_bytes);
CHECK(esp_vision_libs_image_buffer_t, old_buffer, width);
CHECK(esp_vision_libs_image_buffer_t, old_buffer, height);
CHECK(esp_vision_libs_image_buffer_t, old_buffer, stride_bytes);
CHECK(esp_vision_libs_image_buffer_t, old_buffer, format);
static_assert(ESP_VISION_LIBS_GRAY1 == 0 && ESP_VISION_LIBS_RGB565_LE == 2 && ESP_VISION_LIBS_YVYU422 == 9, "pixel values");
int main(void) { return 0; }
""")
        for compiler, language, standard in ((self.cc, "c", "c11"), (self.cxx, "c++", "c++17")):
            self.run_command([compiler, "-x", language, f"-std={standard}", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                              "-I", str(self.installed / "include"), "-fsyntax-only", str(source)])

    def test_task_result_types_are_backend_independent(self):
        public = self.installed / "include"
        source = '''#include "esp_vision_libs/task/results.h"
#include "esp_vision_libs/model/model.h"
int main(void) {
    return sizeof(esp_vision_libs_detection_t) == 0 ||
           sizeof(esp_vision_libs_pose_t) == 0 ||
           sizeof(esp_vision_libs_ocr_region_t) == 0 ||
           sizeof(esp_vision_libs_ocr_text_t) == 0 ||
           sizeof(esp_vision_libs_classification_t) == 0;
}
'''
        for suffix, compiler, standard in (("c", self.cc, "c11"), ("cpp", self.cxx, "c++17")):
            consumer = self.build / f"task-results.{suffix}"
            consumer.write_text(source)
            for backend in (None, "ESPDL", "TFLITE"):
                definitions = [] if backend is None else [
                    "-DCONFIG_ESP_VISION_LIBS_IMAGE=1", f"-DCONFIG_ESP_VISION_LIBS_{backend}=1"]
                with self.subTest(language=suffix, backend=backend):
                    self.run_command([compiler, f"-std={standard}", "-Wall", "-Wextra", "-Werror",
                                      "-pedantic-errors", *definitions, "-I", str(public),
                                      "-fsyntax-only", str(consumer)])

    def test_core_tensor_and_interpolation_without_image(self):
        source = self.build / "core-shared-types.c"
        source.write_text('''#include "esp_vision_libs_context.h"
#include "esp_vision_libs/model/model.h"
int main(void) {
    esp_vision_libs_tensor_view_t input = {NULL, 0};
    esp_vision_libs_tensor_buffer_t output = {NULL, 0, 0, 0};
    esp_vision_libs_interpolation_t interpolation = ESP_VISION_LIBS_BILINEAR;
    return input.data != 0 || output.data != 0 || interpolation != ESP_VISION_LIBS_BILINEAR;
}
''')
        for compiler, standard in ((self.cc, "c11"), (self.cxx, "c++17")):
            self.run_command([compiler, "-x", "c++" if standard == "c++17" else "c",
                              f"-std={standard}", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                              "-DCONFIG_ESP_VISION_LIBS_TFLITE=1", "-I", str(self.installed / "include"),
                              "-fsyntax-only", str(source)])

    def test_image_types_without_image_operations(self):
        source = self.build / "image-types.c"
        source.write_text('''#include "esp_vision_libs/image/types.h"
#include "esp_vision_libs/image/codec.h"
int main(void) {
    esp_vision_libs_colorize_config_t palette = {NULL, 0};
    esp_vision_libs_resize_config_t resize = {ESP_VISION_LIBS_NEAREST};
    esp_vision_libs_codec_t codec = ESP_VISION_LIBS_CODEC_PNG;
    return palette.palette != NULL || resize.interpolation != ESP_VISION_LIBS_NEAREST || codec != ESP_VISION_LIBS_CODEC_PNG;
}
''')
        for compiler, standard in ((self.cc, "c11"), (self.cxx, "c++17")):
            self.run_command([compiler, "-x", "c++" if standard == "c++17" else "c",
                              f"-std={standard}", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                              "-I", str(self.installed / "include"), "-fsyntax-only", str(source)])

    def test_tensor_metadata_without_backend(self):
        source = self.build / "tensor-metadata.c"
        source.write_text('''#include "esp_vision_libs/model/tensor.h"
int main(void) {
    esp_vision_libs_dtype_t dtype = ESP_VISION_LIBS_I8;
    esp_vision_libs_tensor_direction_t direction = ESP_VISION_LIBS_INPUT;
    return sizeof(esp_vision_libs_tensor_info_t) == 0 || dtype != ESP_VISION_LIBS_I8 || direction != ESP_VISION_LIBS_INPUT;
}
''')
        for compiler, standard in ((self.cc, "c11"), (self.cxx, "c++17")):
            self.run_command([compiler, "-x", "c++" if standard == "c++17" else "c",
                              f"-std={standard}", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                              "-I", str(self.installed / "include"), "-fsyntax-only", str(source)])

    def test_model_header_does_not_import_task_results(self):
        source = self.build / "model-no-task.c"
        source.write_text('''#include "esp_vision_libs/model/model.h"
#ifdef ESP_VISION_LIBS_TASK_RESULTS_H
#error Model headers must not import task results
#endif
int main(void) { esp_vision_libs_model_t model = 0; return model != 0; }
''')
        for compiler, standard in ((self.cc, "c11"), (self.cxx, "c++17")):
            self.run_command([compiler, "-x", "c++" if standard == "c++17" else "c",
                              f"-std={standard}", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                              "-I", str(self.installed / "include"), "-fsyntax-only", str(source)])
            dependencies = self.run_command([compiler, "-x", "c++" if standard == "c++17" else "c",
                                             f"-std={standard}", "-I", str(self.installed / "include"), "-M", str(source)])
            self.assertNotIn("/esp_vision_libs/task/", dependencies)

    def test_tracking_types_without_backend(self):
        source = self.build / "tracking-types.c"
        source.write_text('''#include "esp_vision_libs/task/tracking.h"
int main(void) {
    esp_vision_libs_tracker_algorithm_t algorithm = ESP_VISION_LIBS_TRACKER_NANOTRACK;
    return sizeof(esp_vision_libs_tracker_config_t) == 0 || algorithm != ESP_VISION_LIBS_TRACKER_NANOTRACK;
}
''')
        for compiler, standard in ((self.cc, "c11"), (self.cxx, "c++17")):
            self.run_command([compiler, "-x", "c++" if standard == "c++17" else "c",
                              f"-std={standard}", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                              "-I", str(self.installed / "include"), "-fsyntax-only", str(source)])

    def test_qr_and_barcode_gates_are_independent(self):
        source = self.build / "barcode-gates.c"
        include = '#include "esp_vision_libs/task/barcode.h"\n'
        for compiler, standard in ((self.cc, "c11"), (self.cxx, "c++17")):
            command = [compiler, "-x", "c++" if standard == "c++17" else "c",
                       f"-std={standard}", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                       "-I", str(self.installed / "include"), "-fsyntax-only", str(source)]
            for enabled, available, absent in (("FEATURES", "esp_vision_libs_find_qrcodes", "esp_vision_libs_find_barcodes"),
                                                ("BARCODE", "esp_vision_libs_find_barcodes", "esp_vision_libs_find_qrcodes")):
                definitions = [f"-DCONFIG_ESP_VISION_LIBS_{enabled}=1"]
                source.write_text(include + f"int main(void) {{ (void){available}; return 0; }}\n")
                self.run_command([*command, *definitions])
                self.assert_undeclared(source, include, [*command, *definitions], absent)

    def test_core_image_layout_validation_without_image_backend(self):
        source = self.build / "core-layout.c"
        source.write_text('''#include "validation_core.h"
int main(void) {
    unsigned char bytes[8] = {0};
    esp_vision_libs_image_view_t view = {bytes, sizeof(bytes), 1, 1, 2, ESP_VISION_LIBS_YUYV422};
    esp_vision_libs_image_buffer_t out = {bytes, sizeof(bytes), 1, 1, 2, ESP_VISION_LIBS_YVYU422};
    if (!evl_api_image(&view) || !evl_api_destination(&out)) return 1;
    view.size_bytes = 1;
    if (evl_api_image(&view)) return 2;
    view.size_bytes = sizeof(bytes);
    view.stride_bytes = SIZE_MAX;
    view.height = 2;
    if (evl_api_image(&view)) return 3;
    return 0;
}
''')
        for compiler, standard in ((self.cc, "c11"), (self.cxx, "c++17")):
            binary = self.build / f"core-layout-{standard}"
            self.run_command([compiler, "-x", "c++" if standard == "c++17" else "c",
                              f"-std={standard}", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                              "-I", str(self.installed / "include"), "-I", str(self.installed / "src"),
                              str(source), "-o", str(binary)])
            self.run_command([str(binary)])

    def test_s3_workspace_alignment_and_limits(self):
        binary = self.build / "s3_workspace_test"
        self.run_command([self.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pthread",
                          *self.includes, "-DCONFIG_IDF_TARGET_ESP32S3=1",
                          "-DCONFIG_ESP_VISION_LIBS_S3_MEDIAN_PIE=1",
                          str(self.installed / "src/context.c"), str(FIXTURES / "host_port.c"),
                          str(FIXTURES / "s3_workspace_test.c"), "-o", str(binary)])
        self.run_command([str(binary)])

    def test_budget_rollback_workspace_and_concurrency(self):
        self.link_and_run("foundation_test", "VISION_LIBS_FOUNDATION_TEST_PASS")

    def test_core_links_without_imlib_sources_or_headers(self):
        consumer = self.build / "core-only.c"
        consumer.write_text('''#include "esp_vision_libs_context.h"
int main(void) {
    esp_vision_libs_version_t version;
    esp_vision_libs_context_config_t config = {0};
    esp_vision_libs_context_t context = 0;
    config.persistent_internal_limit = 4096;
    config.total_peak_internal_limit = 4096;
    if (esp_vision_libs_get_version(&version) != ESP_VISION_LIBS_OK ||
        esp_vision_libs_context_create(&config, &context) != ESP_VISION_LIBS_OK) return 1;
    return esp_vision_libs_context_destroy(&context) != ESP_VISION_LIBS_OK;
}
''')
        core_sources = [source for source in self.sources if source.name != "imlib_scope.c"]
        core_includes = [item for path in (self.installed / "include", self.installed / "src",
                                           self.installed / "src/port", self.installed / "src/image", FIXTURES)
                         for item in ("-I", str(path))]
        binary = self.build / "core-only"
        self.run_command([self.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                          "-pthread", *core_includes, str(consumer), *map(str, core_sources), "-lm", "-o", str(binary)])
        self.run_command([str(binary)])
        symbols = self.run_command([self.nm, "-g", str(binary)])
        self.assertNotIn("evl_imlib_", symbols)
        self.assertNotIn("evl_imlib_", (self.installed / "src/evl_resource.h").read_text())

    def test_image_validation_does_not_include_inference(self):
        consumer = self.build / "image-validation.c"
        consumer.write_text('#include "validation_image.h"\n')
        dependencies = self.run_command([
            self.cc, "-std=c11", "-DCONFIG_ESP_VISION_LIBS_IMAGE=1", "-MM",
            "-I", str(self.installed / "include"), "-I", str(self.installed / "src/image"),
            "-I", str(self.installed / "src"), str(consumer),
        ])
        self.assertIn("validation_image.h", dependencies)
        self.assertNotIn("esp_vision_libs/model/model.h", dependencies)
        self.assertNotIn("model_validation.h", dependencies)

    def test_public_headers_and_disabled_entry_points(self):
        public = self.installed / "include"
        groups = {
            **{f"esp_vision_libs/image/{name}.h": ("IMAGE",)
               for name in ("transform", "filter", "math", "draw", "statistics")},
            **{f"esp_vision_libs/task/{name}.h": ("IMAGE", "FEATURES")
               for name in ("blob", "geometry", "tag", "template")},
            "esp_vision_libs/image/codec.h": ("IMAGE", "CODEC"),
            "esp_vision_libs/task/barcode.h": ("IMAGE", "FEATURES", "BARCODE"),
            "esp_vision_libs/model/model.h": ("IMAGE", "ESPDL", "TFLITE"),
            "esp_vision_libs/task/classification.h": ("IMAGE", "ESPDL"),
            "esp_vision_libs/task/detection.h": ("IMAGE", "ESPDL"),
            "esp_vision_libs/task/pose.h": ("IMAGE", "ESPDL"),
            "esp_vision_libs/task/ocr.h": ("IMAGE", "ESPDL"),
            "esp_vision_libs/task/tracking.h": ("IMAGE", "ESPDL", "TRACKING"),
        }
        core = [declaration for name in ("esp_vision_libs_context.h", "esp_vision_libs_types.h")
                for declaration in DECLARATION.findall((public / name).read_text())]
        families = {name: DECLARATION.findall((public / name).read_text())
                    for name in groups}
        expected = (FIXTURES / "public_symbols.txt").read_text().splitlines()
        self.assertEqual(sorted(symbol for family in (core, *families.values())
                                for _, symbol, _ in family), expected)
        exported = self.run_command([self.nm, "-g", "--defined-only", *map(str, self.objects)])
        public_exports = re.findall(r"\bT\s+(esp_vision_libs_\w+)$", exported, re.M)
        self.assertEqual(sorted(public_exports), sorted(name for _, name, _ in core))

        for suffix, compiler, standard in (("c", self.cc, "c11"), ("cpp", self.cxx, "c++17")):
            consumer = self.build / f"public-header.{suffix}"
            compile_only = [compiler, f"-std={standard}", "-Wall", "-Wextra", "-Werror",
                            "-pedantic-errors", "-I", str(public), "-fsyntax-only", str(consumer)]
            for family, capabilities in groups.items():
                with self.subTest(language=suffix, family=family):
                    include = f'#include "{family}"\n'
                    references = self.reference_declarations(families[family])
                    consumer.write_text(include + references)
                    defines = [f"-DCONFIG_ESP_VISION_LIBS_{capability}=1" for capability in capabilities]
                    self.run_command([*compile_only, *defines])
                    if family == "esp_vision_libs/model/model.h":
                        self.assert_undeclared(consumer, include, [*compile_only, defines[0], defines[2]],
                                               "esp_vision_libs_model_get_profile")
                    else:
                        self.assert_undeclared(consumer, include, [*compile_only, *defines[:-1]],
                                               families[family][0][1])
                    self.assert_undeclared(consumer, include, compile_only, families[family][0][1])
                    if family == "esp_vision_libs/image/transform.h":
                        self.assert_undeclared(consumer, include, [*compile_only, *defines],
                                               "ESP_VISION_LIBS_COLOR_MAP_RAINBOW")
                    if family == "esp_vision_libs/task/tracking.h":
                        self.assert_undeclared(consumer, include, [*compile_only, defines[0], defines[2]],
                                               "esp_vision_libs_tracker_create")

            consumer.write_text('#include "esp_vision_libs/model/model.h"\n'
                                'int main(void) { return (int)(sizeof(esp_vision_libs_model_config_t) + '
                                'sizeof(esp_vision_libs_model_info_t) + sizeof(esp_vision_libs_model_profile_t)); }\n')
            self.run_command(compile_only)

            consumer.write_text('#include "esp_vision_libs_context.h"\n' +
                                self.reference_declarations(core) +
                                'int main(void) { esp_vision_libs_capabilities_t caps; '
                                'return esp_vision_libs_get_capabilities(&caps) != ESP_VISION_LIBS_OK || '
                                'caps.pixel_formats || caps.codec_decode_mask || caps.codec_encode_mask || '
                                'caps.tag_families || caps.backend_mask || '
                                'caps.espdl_task_mask || caps.tflite_task_mask; }\n')
            binary = self.build / f"consumer-{suffix}"
            self.run_command([compiler, f"-std={standard}", "-I", str(public), str(consumer),
                              *map(str, self.objects), "-pthread", "-lm", "-o", str(binary)])
            self.run_command([str(binary)])

    @staticmethod
    def reference_declarations(declarations):
        return "".join(f"{result} (*volatile reference_{name})({parameters}) = {name};\n"
                       for result, name, parameters in declarations)

    def assert_undeclared(self, source, include, command, symbol):
        source.write_text(include + f"int main(void) {{ (void){symbol}; return 0; }}\n")
        result = subprocess.run(command, cwd=self.build, env=self.environment,
                                capture_output=True, text=True, timeout=60)
        self.assertNotEqual(result.returncode, 0)
        self.assertRegex(result.stderr, rf"(?m)^.*error:.*{symbol}.*(?:undeclared|not declared)")

    def test_model_execution_mode_availability(self):
        source = self.build / "execution-mode.c"
        source.write_text(
            '#include "esp_vision_libs/model/model.h"\n'
            '#include <assert.h>\n'
            'int main(void) {\n'
            '    assert(esp_vision_libs_model_supports_execution_mode(ESP_VISION_LIBS_ESPDL, ESP_VISION_LIBS_EXECUTION_SINGLE_CORE) == ESP_VISION_LIBS_HAS_ESPDL);\n'
            '    assert(esp_vision_libs_model_supports_execution_mode(ESP_VISION_LIBS_TFLITE, ESP_VISION_LIBS_EXECUTION_SINGLE_CORE));\n'
            '    assert(!esp_vision_libs_model_supports_execution_mode(ESP_VISION_LIBS_TFLITE, ESP_VISION_LIBS_EXECUTION_AUTO));\n'
            '    assert(esp_vision_libs_model_supports_execution_mode(ESP_VISION_LIBS_ESPDL, ESP_VISION_LIBS_EXECUTION_AUTO) == EXPECT_AUTO);\n'
            '    assert(!esp_vision_libs_model_supports_execution_mode(ESP_VISION_LIBS_ESPDL, (esp_vision_libs_execution_mode_t) 2));\n'
            '    return 0;\n'
            '}\n'
        )
        for target, cores, espdl, auto in (("ESP32P4", 2, 1, 1), ("ESP32S3", 2, 1, 1),
                                           ("ESP32P4", 1, 1, 0), ("ESP32S3", 1, 1, 0),
                                           ("ESP32S31", 2, 1, 0), ("ESP32P4", 2, 0, 0)):
            with self.subTest(target=target, cores=cores, espdl=espdl):
                binary = self.build / "execution-mode"
                self.run_command([
                    self.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", *self.includes,
                    f"-DCONFIG_IDF_TARGET_{target}=1", f"-DCONFIG_FREERTOS_NUMBER_OF_CORES={cores}",
                    "-DCONFIG_ESP_VISION_LIBS_IMAGE=1", f"-DCONFIG_ESP_VISION_LIBS_ESPDL={espdl}",
                    "-DCONFIG_ESP_VISION_LIBS_TFLITE=1", f"-DEXPECT_AUTO={auto}",
                    str(source), str(self.installed / "src/capabilities.c"),
                    str(self.installed / "src/model/execution_mode.c"), "-o", str(binary),
                ])
                self.run_command([str(binary)])

    def test_image_capabilities(self):
        source = self.build / "image-capabilities.c"
        source.write_text('''#include "esp_vision_libs_context.h"
#include <assert.h>
int main(void) {
    esp_vision_libs_capabilities_t caps;
    assert(esp_vision_libs_get_capabilities(&caps) == ESP_VISION_LIBS_OK);
    assert(caps.pixel_formats == (ESP_VISION_LIBS_HAS_IMAGE ? UINT64_C(0x3ff) : 0));
    return 0;
}
''')
        for image in (0, 1):
            with self.subTest(image=image):
                binary = self.build / f"image-capabilities-{image}"
                self.run_command([
                    self.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", *self.includes,
                    f"-DCONFIG_ESP_VISION_LIBS_IMAGE={image}",
                    str(source), str(self.installed / "src/capabilities.c"),
                    str(self.installed / "src/model/execution_mode.c"), "-o", str(binary),
                ])
                self.run_command([str(binary)])

    def test_backend_and_task_capabilities(self):
        source = self.build / "task-capabilities.c"
        source.write_text('''#include "esp_vision_libs_context.h"
#include <assert.h>
int main(void) {
    esp_vision_libs_capabilities_t caps;
    assert(esp_vision_libs_get_capabilities(&caps) == ESP_VISION_LIBS_OK);
    assert(caps.backend_mask == ((ESP_VISION_LIBS_HAS_ESPDL ? ESP_VISION_LIBS_CAP_BACKEND_ESPDL : 0) |
                                 (ESP_VISION_LIBS_HAS_TFLITE ? ESP_VISION_LIBS_CAP_BACKEND_TFLITE : 0)));
    assert(caps.espdl_task_mask == (ESP_VISION_LIBS_HAS_ESPDL ? (0x7fU |
           (ESP_VISION_LIBS_HAS_TRACKING ? ESP_VISION_LIBS_CAP_TASK_TRACK_NANOTRACK : 0)) : 0));
    assert(caps.tflite_task_mask == (ESP_VISION_LIBS_HAS_TFLITE ? ESP_VISION_LIBS_CAP_TASK_CLASSIFY_IMAGENET : 0));
    return 0;
}
''')
        for espdl, tflite, tracking in ((0, 0, 0), (1, 0, 0), (1, 0, 1), (0, 1, 0), (1, 1, 1)):
            with self.subTest(espdl=espdl, tflite=tflite, tracking=tracking):
                binary = self.build / f"task-capabilities-{espdl}-{tflite}-{tracking}"
                self.run_command([
                    self.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", *self.includes,
                    "-DCONFIG_ESP_VISION_LIBS_IMAGE=1", f"-DCONFIG_ESP_VISION_LIBS_ESPDL={espdl}",
                    f"-DCONFIG_ESP_VISION_LIBS_TFLITE={tflite}", f"-DCONFIG_ESP_VISION_LIBS_TRACKING={tracking}",
                    str(source), str(self.installed / "src/capabilities.c"),
                    str(self.installed / "src/model/execution_mode.c"), "-o", str(binary),
                ])
                self.run_command([str(binary)])

    def test_model_image_metadata_eligibility(self):
        binary = self.build / "image-metadata"
        self.run_command([self.cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                          "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-no-pie",
                          "-DCONFIG_ESP_VISION_LIBS_TFLITE=1", "-I", str(self.installed / "include"),
                          "-I", str(self.installed / "src/model"),
                          str(ROOT / "tools/tests/vision_libs_s2/image_metadata_contract.cpp"), "-o", str(binary)])
        self.assertIn("IMAGE_METADATA_PASS", self.run_command([str(binary)]))

    def test_detector_metadata_profiles(self):
        binary = self.build / "detector-metadata"
        self.run_command([self.cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                          "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-no-pie",
                          "-DCONFIG_ESP_VISION_LIBS_ESPDL=1", *self.includes,
                          "-I", str(self.installed / "src/model"), "-I", str(self.installed / "src/task"),
                          str(ROOT / "tools/tests/vision_libs_s2/detector_metadata_contract.cpp"), "-o", str(binary)])
        self.assertIn("DETECTOR_METADATA_PASS", self.run_command([str(binary)]))

    def test_installation_has_no_reverse_or_repository_dependencies(self):
        self.assertTrue((self.installed / "include/esp_vision_libs.h").exists())
        self.assertFalse((self.installed / "include/esp_vision_libs/core").exists())
        self.assertFalse((self.installed / "src/core").exists())
        self.assertFalse((self.installed / "include/esp_vision_libs_image.h").exists())
        self.assertFalse((self.installed / "include/esp_vision_libs_codec.h").exists())
        self.assertFalse((self.installed / "include/esp_vision_libs_features.h").exists())
        self.assertFalse((self.installed / "include/esp_vision_libs_barcode.h").exists())
        self.assertFalse((self.installed / "include/esp_vision_libs_inference.h").exists())
        self.assertFalse((self.installed / "include/esp_vision_libs_tracking.h").exists())
        header = (self.installed / "include/esp_vision_libs_context.h").read_text()
        self.assertEqual(set(re.findall(r"#\s*include\s*[<\"]([^>\"]+)", header)),
                         {"esp_vision_libs_types.h", "sdkconfig.h"})
        forbidden = re.compile(r"(?:py/|mp_obj_t|mp_raise|mp_hal_|qstrdefs|micropython|vision_runtime\.h|lua\.h|../../platform)")
        # Check the foundation build's actual sources/private headers. Canonical
        # third-party files also serve the legacy firmware; S2 dependency-file
        # scans verify the native preprocessed branches separately.
        checked = [path for path in self.sources if self.installed in path.parents]
        checked += [*self.installed.joinpath("src").glob("*.h"),
                    *self.installed.joinpath("src/image").glob("*.h"),
                    *self.installed.joinpath("src/port").glob("*.h"),
                    self.installed / "CMakeLists.txt"]
        for path in checked:
            # Check executable source, not prose which may document the boundary.
            content = re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(), flags=re.S)
            self.assertIsNone(forbidden.search(content), str(path))
        undefined = self.run_command([self.nm, "-u", *map(str, self.objects)])
        self.assertNotRegex(undefined, r"\b(?:mp_|nlr_|qstr_|esp_vision_runtime_|lua_)[A-Za-z0-9_]*")
        cmake = (self.installed / "CMakeLists.txt").read_text()
        self.assertNotRegex(cmake, r"\.\./(?:platform|lib|components)")
        self.assertNotRegex(undefined, r"\b(?:tflite|dl::|ZXing)")

    def test_memory_safety_with_sanitizers(self):
        binary = self.build / "foundation-sanitized"
        self.run_command([self.cc, "-std=c11", "-g", "-O1", "-pthread",
                          "-fsanitize=address,undefined", "-fno-omit-frame-pointer", *self.includes,
                          *map(str, self.sources), str(FIXTURES / "foundation_test.c"), "-lm", "-o", str(binary)])
        self.assertIn("VISION_LIBS_FOUNDATION_TEST_PASS", self.run_command([str(binary)], timeout=20))

    def test_optimized_error_unwind(self):
        binary = self.build / "foundation-optimized"
        self.run_command([self.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                          "-pthread", *self.includes, *map(str, self.sources),
                          str(FIXTURES / "foundation_test.c"), "-lm", "-o", str(binary)])
        self.assertIn("VISION_LIBS_FOUNDATION_TEST_PASS", self.run_command([str(binary)], timeout=20))


if __name__ == "__main__":
    unittest.main()
