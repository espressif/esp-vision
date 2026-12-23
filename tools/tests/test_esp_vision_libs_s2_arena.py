# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Independently exercise the ESP-DL allocation guard and its build boundary."""
import hashlib
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LIBS = ROOT / "components/esp_vision_libs"
FIXTURES = ROOT / "tools/tests/vision_libs_s2"


class EspVisionLibsArenaTests(unittest.TestCase):
    def setUp(self):
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-s2-tests"))
        work.mkdir(parents=True, exist_ok=True)
        temporary = tempfile.TemporaryDirectory(prefix="arena-", dir=work)
        self.addCleanup(temporary.cleanup)
        self.build = Path(temporary.name)
        self.environment = dict(os.environ, TMPDIR=str(self.build), TMP=str(self.build), TEMP=str(self.build))

    def command(self, args, success=True):
        result = subprocess.run(args, cwd=self.build, env=self.environment,
                                capture_output=True, text=True, timeout=60)
        if success:
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0)
        return result.stdout + result.stderr

    def test_task_owner_limits_and_concurrency(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++17 compiler required")
        binary = self.build / "arena-gate"
        self.command([compiler, "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread",
                      "-I", str(FIXTURES / "stubs"), "-I", str(LIBS / "src/port"),
                      str(LIBS / "src/port/espdl_arena_gate.cpp"), str(FIXTURES / "arena_gate_test.cpp"),
                      "-o", str(binary)])
        self.assertIn("VISION_LIBS_S2_ARENA_GATE_PASS", self.command([str(binary)]))

    def configure(self, source, success=True, duplicate=False, ownership=False):
        cmake = shutil.which("cmake")
        if not cmake:
            self.skipTest("CMake required")
        component = self.build / "upstream"
        allocator = component / "dl/model/src/dl_model_context.cpp"
        allocator.parent.mkdir(parents=True)
        allocator.write_bytes(source)
        if ownership:
            upstream = Path(os.environ["ESP_VISION_ESPDL_COMPONENT_DIR"]) / "dl/model/src"
            for name in ("dl_model_base.cpp", "dl_memory_manager_greedy.cpp"):
                shutil.copyfile(upstream / name, allocator.parent / name)
        manifest = self.build / "CMakeLists.txt"
        manifest.write_text(f'''cmake_minimum_required(VERSION 3.16)
project(arena_guard_check CXX)
add_library(fake_dl STATIC "{allocator}")
{'target_sources(fake_dl PRIVATE "' + str(allocator) + '")' if duplicate else ''}
function(idf_component_get_property out component key)
  if(key STREQUAL "COMPONENT_DIR")
    set(${{out}} "{component}" PARENT_SCOPE)
  else()
    set(${{out}} fake_dl PARENT_SCOPE)
  endif()
endfunction()
include("{LIBS / 'cmake/espdl_arena.cmake'}")
evl_configure_espdl_arena("{LIBS}")
if({"ON" if ownership else "OFF"})
  target_sources(fake_dl PRIVATE "{allocator.parent}/dl_model_base.cpp" "{allocator.parent}/dl_memory_manager_greedy.cpp")
  include("{LIBS / 'cmake/espdl_ownership.cmake'}")
  evl_configure_espdl_ownership("{LIBS}")
endif()
get_target_property(actual fake_dl SOURCES)
file(WRITE "${{CMAKE_BINARY_DIR}}/actual-sources.txt" "${{actual}}")
''')
        before = hashlib.sha256(allocator.read_bytes()).digest()
        output = self.command([cmake, "-S", str(self.build), "-B", str(self.build / "build")], success)
        self.assertEqual(before, hashlib.sha256(allocator.read_bytes()).digest(), "Registry source was mutated")
        return output

    def test_unknown_allocator_revision_fails_closed(self):
        output = self.configure(b"int unrelated_revision;\n", success=False)
        self.assertIn("Unsupported ESP-DL ModelContext source", output)
        self.assertFalse((self.build / "build/espdl_arena/dl_model_context.cpp").exists())

    def approved_allocator(self):
        configured = os.environ.get("ESP_VISION_ESPDL_COMPONENT_DIR")
        if not configured:
            self.skipTest("Set ESP_VISION_ESPDL_COMPONENT_DIR to test the pinned registry allocator")
        return (Path(configured) / "dl/model/src/dl_model_context.cpp").read_bytes()

    def test_pinned_build_copy_guards_before_original_allocation(self):
        original = self.approved_allocator()
        self.configure(original)
        generated = (self.build / "build/espdl_arena/dl_model_context.cpp").read_text()
        declaration = "bool ModelContext::root_alloc(size_t internal_size, size_t psram_size, int alignment)\n{"
        body = generated.split(declaration, 1)[1]
        self.assertTrue(body.startswith("\n    if (!evl_espdl_arena_allow(internal_size, psram_size)) {\n        return false;\n    }"))
        guard = "\n    if (!evl_espdl_arena_allow(internal_size, psram_size)) {\n        return false;\n    }"
        restored = generated.split('#include "evl_espdl_arena.h"\n', 1)[1].replace(guard, "", 1)
        for pool in ("psram", "internal"):
            failure = f"        if (!m_{pool}_root) {{\n            evl_espdl_arena_note_allocation_failure();"
            self.assertEqual(restored.count(failure), 1)
            restored = restored.replace(failure, f"        if (!m_{pool}_root) {{", 1)
        self.assertEqual(restored.encode(), original)
        sources = (self.build / "build/actual-sources.txt").read_text().split(";")
        self.assertEqual(sum(Path(p).name == "dl_model_context.cpp" for p in sources), 1)
        self.assertIn(str(self.build / "build/espdl_arena/dl_model_context.cpp"), sources)
        self.assertIn(str(LIBS / "src/port/espdl_arena_gate.cpp"), sources)

    def test_pinned_graph_defers_only_the_libs_placeholder(self):
        self.configure(self.approved_allocator(), ownership=True)
        model = self.build / "build/espdl_ownership/dl_model_base.cpp"
        self.assertIn(str(model), (self.build / "build/actual-sources.txt").read_text().split(";"))
        generated = model.read_text()
        guard = "if ((fbs_model || !evl_espdl_arena_active()) && this->load(fbs_model) == ESP_OK)"
        self.assertEqual(generated.count(guard), 1)
        # The backend must still diagnose real null loads, including external callers.
        self.assertIn('ESP_LOGE(TAG, "Fail to load model");', generated)

    def test_duplicate_allocator_compilation_is_rejected(self):
        output = self.configure(self.approved_allocator(), success=False, duplicate=True)
        self.assertIn("Expected exactly one ESP-DL ModelContext compilation input", output)


if __name__ == "__main__":
    unittest.main()
