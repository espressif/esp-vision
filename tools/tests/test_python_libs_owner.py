# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise the actual Python consumer owner cleanup through public Libs handles."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from test_jpeg_validation import function

ROOT = Path(__file__).resolve().parents[2]

HARNESS = r'''
#include <assert.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "ev_memory.h"
#include "py_libs_model.h"
static py_libs_owner_t *owners;
static int tracker_busy, model_busy, context_busy, freed_assets, logged;
static void *assets[3];
void *esp_vision_memory_malloc_preferred(size_t size, uint32_t required_caps,
        esp_vision_memory_preference_t preference) {
    assert(size == sizeof(py_libs_owner_t));
    assert(required_caps == MALLOC_CAP_8BIT && preference == ESP_VISION_MEMORY_PREFER_SPIRAM);
    void *allocation = malloc(size);
    assert(allocation);
    memset(allocation, 0xa5, size);
    return allocation;
}
static void tracked_free(void *p) {
    for(int i=0;i<3;i++)if(p && p==assets[i]){assets[i]=NULL;freed_assets++;}
    free(p);
}
static esp_vision_libs_context_t py_libs_context(size_t bytes) {(void)bytes;return (void *)(uintptr_t)1;}
static void py_libs_finish(esp_vision_libs_context_t c,esp_vision_libs_status_t s) {(void)c;(void)s;abort();}
esp_vision_libs_status_t esp_vision_libs_tracker_destroy(esp_vision_libs_tracker_t *p) {
    if(tracker_busy)return ESP_VISION_LIBS_BUSY;
    *p=NULL;return ESP_VISION_LIBS_OK;
}
esp_vision_libs_status_t esp_vision_libs_model_unload(esp_vision_libs_model_t *p) {
    if(model_busy)return ESP_VISION_LIBS_BUSY;
    *p=NULL;return ESP_VISION_LIBS_OK;
}
esp_vision_libs_status_t esp_vision_libs_context_destroy(esp_vision_libs_context_t *p) {
    if(context_busy)return ESP_VISION_LIBS_BUSY;
    *p=NULL;return ESP_VISION_LIBS_OK;
}
static void (*abort_callback)(void *);
static void *abort_arg;
static void nlr_push_jump_callback(nlr_jump_callback_node_t *node,void (*fn)(void *)) {abort_arg=node;abort_callback=fn;}
#define ESP_LOGE(...) ((void)++logged)
#define free tracked_free
'''
CASES = r'''
int main(void) {
    py_libs_owner_t *owner=py_libs_owner_new(0);
    assert(owner && owners==owner);
    assert(py_libs_owner_close(&owner)==ESP_VISION_LIBS_OK && !owners && !owner);
    assert(py_libs_owner_close(&owner)==ESP_VISION_LIBS_OK);
    owner=py_libs_owner_new(0);owner->model=(void *)(uintptr_t)2;owner->tracker=(void *)(uintptr_t)3;
    for(int i=0;i<3;i++){assets[i]=malloc(16);assert(assets[i]);owner->assets[i]=assets[i];}
    tracker_busy=1;
    assert(py_libs_owner_close(&owner)==ESP_VISION_LIBS_BUSY);
    assert(owner && owner->tracker && owner->model && owner->context && !freed_assets);
    tracker_busy=0;model_busy=1;
    assert(py_libs_owner_close(&owner)==ESP_VISION_LIBS_BUSY);
    assert(owner && !owner->tracker && owner->model && owner->context && !freed_assets);
    model_busy=0;context_busy=1;
    assert(py_libs_owner_close(&owner)==ESP_VISION_LIBS_BUSY);
    assert(owner && !owner->tracker && !owner->model && owner->context && !freed_assets);
    context_busy=0;
    assert(py_libs_owner_close(&owner)==ESP_VISION_LIBS_OK);
    assert(!owner && !owners && freed_assets==3);
    // Construction exceptions run the real owner guard; BUSY remains registered.
    py_libs_owner_guard_t guard;
    owner=py_libs_owner_new(0);py_libs_owner_guard(&guard,&owner);
    assert(abort_callback && abort_arg==&guard);
    context_busy=1;abort_callback(abort_arg);assert(owner && owners==owner);
    py_libs_models_reset();assert(owners==owner && logged==1);
    context_busy=0;py_libs_models_reset();assert(!owners);
    owner=NULL;
    owner=py_libs_owner_new(0);py_libs_owner_guard(&guard,&owner);
    abort_callback(abort_arg);assert(!owner && !owners);
    return 0;
}
'''


class PythonLibsOwnerTests(unittest.TestCase):
    def test_feature_payload_alloc_failure_preserves_gc_roots_and_unwinds_after_native(self):
        cc = shutil.which("cc")
        if not cc:
            self.skipTest("native C compiler unavailable")
        source = (ROOT / "modules/py_image.c").read_text()
        start = source.index("typedef struct {\n    void *volatile source_pixels;")
        end = source.index("\n#endif", start)
        declarations = r'''
#include <assert.h>
#include <setjmp.h>
#include <stdint.h>
#include "esp_vision_libs.h"
#include "esp_vision_libs/task/result_allocator.h"

typedef uintptr_t mp_obj_t;
typedef struct nlr_buf {
    jmp_buf jump;
    struct nlr_buf *previous;
    void *volatile ret_val;
} nlr_buf_t;
static nlr_buf_t *current;
static unsigned frees, finished, native_returned;
#define MP_OBJ_NULL ((mp_obj_t)0)
#define MP_OBJ_FROM_PTR(p) ((mp_obj_t)(uintptr_t)(p))
#define MICROPY_BYTES_PER_GC_BLOCK 16
#define nlr_push(p) ((p)->previous = current, current = (p), setjmp((p)->jump))
#define nlr_pop() (current = current->previous)
static _Noreturn void nlr_raise(mp_obj_t exception)
{
    nlr_buf_t *top = current;
    assert(top);
    top->ret_val = (void *)(uintptr_t)exception;
    nlr_pop();
    longjmp(top->jump, 1);
}
static void *allocate_bytes(size_t size);
#define m_new(type, count) ((type *)allocate_bytes((count) * sizeof(type)))
esp_vision_libs_status_t esp_vision_libs_context_destroy(esp_vision_libs_context_t *context)
{
    assert(native_returned && *context);
    *context = NULL;
    ++frees;
    return ESP_VISION_LIBS_OK;
}
static void py_libs_finish(esp_vision_libs_context_t context, esp_vision_libs_status_t status)
{
    assert(native_returned && context && status == ESP_VISION_LIBS_OK);
    ++finished;
}
'''
        harness = r'''
static _Alignas(16) uint8_t items[32];
static uint8_t payload[8], pixels[4];
static py_image_feature_allocation_t allocation;
static unsigned calls, fail_payload;
static void *allocate_bytes(size_t size)
{
    if (++calls == 1) {
        assert(size == sizeof(items));
        return items;
    }
    assert(size == sizeof(payload) && allocation.items == items && allocation.source_pixels == pixels);
    if (fail_payload) {
        nlr_raise(123);
    }
    return payload;
}
int main(void)
{
    const esp_vision_libs_context_t context = (esp_vision_libs_context_t)(uintptr_t)1;
    esp_vision_libs_result_storage_t storage = {0};
    allocation.source_pixels = pixels;
    fail_payload = 1;
    assert(py_image_reserve_feature(&allocation, sizeof(items), 16, sizeof(payload), &storage) ==
           ESP_VISION_LIBS_CALLBACK_ERROR);
    assert(allocation.exception == 123 && !storage.items && !storage.payload);
    assert(calls == 2 && !frees && !finished);
    native_returned = 1;
    nlr_buf_t user;
    if (!nlr_push(&user)) {
        py_image_finish_feature(context, ESP_VISION_LIBS_CALLBACK_ERROR, &allocation);
        assert(0);
    }
    assert((uintptr_t)user.ret_val == 123 && frees == 1 && !finished);
    allocation.exception = 0;
    calls = fail_payload = 0;
    assert(py_image_reserve_feature(&allocation, sizeof(items), 16, sizeof(payload), &storage) ==
           ESP_VISION_LIBS_OK);
    assert(storage.items == items && storage.payload == payload && calls == 2);
    py_image_finish_feature(context, ESP_VISION_LIBS_OK, &allocation);
    assert(finished == 1);
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            test = path / "feature.c"
            test.write_text(declarations + source[start:end] + "\n" + harness)
            binary = path / "feature"
            subprocess.run(
                [cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                 "-I", str(ROOT / "components/esp_vision_libs/include"),
                 str(test), "-o", str(binary)],
                check=True,
            )
            subprocess.run([str(binary)], check=True)

    def test_in_place_filter_borrows_initialized_owner_buffer(self):
        cc = shutil.which('cc')
        if not cc:
            self.skipTest('native C compiler unavailable')
        source = (ROOT / 'modules/py_libs.c').read_text()
        header = (ROOT / 'modules/py_libs.h').read_text()
        helper = function(source, 'esp_vision_libs_image_view_t py_libs_buffer_view(')
        macro_start = header.index('#define PY_LIBS_FILTER_WITH_WORKSPACE(')
        macro_end = header.index('#define PY_LIBS_DRAW(')
        macro = header[macro_start:macro_end]
        harness = r'''#include <assert.h>
#include <stdint.h>
#include "esp_vision_libs_context.h"
struct image { uint8_t *data; };
static uint8_t pixels[24];
static int calls;
static void py_libs_check(esp_vision_libs_status_t status) { assert(status == ESP_VISION_LIBS_OK); }
static esp_vision_libs_image_buffer_t py_libs_buffer(const struct image *image) {
    return (esp_vision_libs_image_buffer_t){image->data, sizeof(pixels), 4, 3, 8, ESP_VISION_LIBS_GRAY8};
}
static size_t py_libs_workspace(const struct image *image) { (void)image; return 1; }
static esp_vision_libs_context_t py_libs_context(size_t size) {
    assert(size == 1); return (esp_vision_libs_context_t)(uintptr_t)1;
}
static void py_libs_finish(esp_vision_libs_context_t context, esp_vision_libs_status_t status) {
    assert(context == (esp_vision_libs_context_t)(uintptr_t)1); py_libs_check(status);
}
static esp_vision_libs_status_t filter(esp_vision_libs_context_t context,
        const esp_vision_libs_image_view_t *source, const void *roi, const void *config,
        esp_vision_libs_image_buffer_t *destination) {
    assert(context && !roi && !config && source->data == pixels && destination->data == pixels);
    assert(source->size_bytes == sizeof(pixels) && source->width == 4 && source->height == 3);
    assert(source->stride_bytes == 8 && source->format == ESP_VISION_LIBS_GRAY8);
    assert(((const uint8_t *)source->data)[8] == 7); ((uint8_t *)destination->data)[8] = 9; ++calls;
    return ESP_VISION_LIBS_OK;
}
'''
        main = r'''
int main(void) {
    struct image owner = {pixels}; pixels[8] = 7;
    PY_LIBS_FILTER(filter, &owner, NULL);
    assert(calls == 1 && owner.data == pixels && pixels[8] == 9);
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            test = path / 'test.c'
            test.write_text(harness + helper + '\n' + macro + main)
            binary = path / 'test'
            libs = ROOT / 'components/esp_vision_libs'
            result = subprocess.run([cc, '-std=c11', '-Wall', '-Wextra', '-Werror',
                                     '-I', str(libs / 'include'), str(test),
                                     str(libs / 'src/image_view.c'), '-o', str(binary)],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            result = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_busy_partial_cleanup_guard_and_reset(self):
        cc = shutil.which('cc')
        if not cc:
            self.skipTest('native C compiler unavailable')
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / 'py').mkdir()
            (path / 'py/obj.h').write_text('#pragma once\n')
            (path / 'py/nlr.h').write_text('#pragma once\ntypedef struct {void *previous;} nlr_jump_callback_node_t;\n')
            (path / 'esp_heap_caps.h').write_text('#pragma once\n#define MALLOC_CAP_8BIT (1U << 2)\n')
            source = (ROOT / 'modules/py_libs_model.c').read_text()
            selected = ''.join(function(source, signature) for signature in (
                'py_libs_owner_t *py_libs_owner_new(',
                'esp_vision_libs_status_t py_libs_owner_close(',
                'static void owner_abort(',
                'void py_libs_owner_guard(',
                'void py_libs_models_reset('))
            (path / 'test.c').write_text(HARNESS + selected + CASES)
            binary = path / 'test'
            result = subprocess.run([cc, '-std=c11', '-Wall', '-Wextra', '-Werror',
                                     '-DCONFIG_ESP_VISION_LIBS_ESPDL=1', '-DCONFIG_ESP_VISION_LIBS_TRACKING=1',
                                     '-I', str(path), '-I', str(ROOT / 'modules'),
                                     '-I', str(ROOT / 'platform'),
                                     '-I', str(ROOT / 'components/esp_vision_libs/include'),
                                     str(path / 'test.c'), '-o', str(binary)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            result = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
