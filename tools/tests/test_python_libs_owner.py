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
#include <setjmp.h>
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
static size_t model_workspace, psram_largest, expected_arena_limit=64*1024;
static size_t psram_free=20*1024*1024, resident_arena[64];
static int fail_load;
static unsigned asset_allocations, model_loads, next_context, context_count, dma_calls, dma_reject_call;
static esp_vision_memory_dma_headroom_t dma_rejection = ESP_VISION_MEMORY_DMA_HEADROOM_LOW_TOTAL;
static bool fail_psram_workspace;
static jmp_buf memory_error;
static const char *memory_error_text;

static void py_libs_check(esp_vision_libs_status_t status) {
    if (status==ESP_VISION_LIBS_NO_MEMORY)longjmp(memory_error,1);
    assert(status==ESP_VISION_LIBS_OK);
}

static size_t heap_caps_get_free_size(uint32_t caps) {
    assert(caps==(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    return psram_free;
}
esp_vision_memory_dma_headroom_t esp_vision_memory_dma_headroom(void) {
    return ++dma_calls == dma_reject_call ? dma_rejection : ESP_VISION_MEMORY_DMA_HEADROOM_OK;
}
static size_t heap_caps_get_largest_free_block(uint32_t caps) {
    assert(caps==(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    return psram_largest;
}

esp_vision_libs_status_t esp_vision_libs_context_create(
        const esp_vision_libs_context_config_t *config, esp_vision_libs_context_t *ctx) {
    if (fail_psram_workspace && config->workspace_psram_bytes) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    if (config->workspace_internal_bytes) {
        assert(config->allow_psram_fallback_to_internal && !config->workspace_psram_bytes);
    } else {
        assert(!config->allow_psram_fallback_to_internal);
        model_workspace=config->workspace_psram_bytes;
    }
    assert(++next_context<64);
    context_count++;
    *ctx=(void *)(uintptr_t)next_context;
    return ESP_VISION_LIBS_OK;
}

void *esp_vision_memory_aligned_alloc_caps(size_t alignment, size_t size, uint32_t caps) {
    assert(caps==(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    assert(alignment==16 && size==16);
    asset_allocations++;
    return psram_largest>=size ? malloc(size) : NULL;
}

typedef struct {int opened;} file_t;
typedef struct {int unused;} file_guard_t;
#define FA_READ 1
#define FA_OPEN_EXISTING 0
#define MP_ERROR_TEXT(text) text
#define mp_raise_ValueError(text) abort()
#define mp_raise_msg(type, text) raise_memory_error(text)
static _Noreturn void raise_memory_error(const char *text) {
    memory_error_text = text;
    longjmp(memory_error, 1);
}
static void file_guard_begin(file_guard_t *guard,file_t *fp) {(void)guard;(void)fp;}
static void file_open(file_t *fp,const char *path,bool buffered,uint32_t flags) {
    assert(!strcmp(path,"weights") && !buffered && flags==FA_READ);
    fp->opened=1;
}
static size_t file_size(file_t *fp) {assert(fp->opened);return 16;}
static void file_read(file_t *fp,void *data,size_t bytes) {assert(fp->opened);memset(data,3,bytes);}
static void file_close(file_t *fp) {assert(fp->opened);fp->opened=0;}
static void nlr_pop_jump_callback(bool run) {assert(!run);}

esp_vision_libs_status_t esp_vision_libs_model_load(esp_vision_libs_context_t context,
        const esp_vision_libs_model_config_t *config,esp_vision_libs_model_t *out) {
    assert(context && config->backend==ESP_VISION_LIBS_TFLITE);
    assert(config->weights.kind==ESP_VISION_LIBS_MEMORY_BORROW);
    assert(config->weights.data && config->weights.size_bytes==16);
    assert(config->arena_limit_bytes==expected_arena_limit);
    if (fail_load) return ESP_VISION_LIBS_NO_MEMORY;
    resident_arena[(uintptr_t)context]=expected_arena_limit;
    model_loads++;
    *out=(void *)(uintptr_t)2;
    return ESP_VISION_LIBS_OK;
}
esp_vision_libs_status_t esp_vision_libs_context_get_memory_info(
        esp_vision_libs_context_t context,esp_vision_libs_memory_info_t *info) {
    *info=(esp_vision_libs_memory_info_t){.model_arena_bytes=resident_arena[(uintptr_t)context]};
    return ESP_VISION_LIBS_OK;
}
static void py_libs_finish(esp_vision_libs_context_t context,esp_vision_libs_status_t status) {
    assert(esp_vision_libs_context_destroy(&context)==ESP_VISION_LIBS_OK);
    py_libs_check(status);
}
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
    assert(context_count && *p);
    context_count--;
    resident_arena[(uintptr_t)*p]=0;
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

    py_tflite_model_obj_t wrapper = {py_libs_owner_new(0)};
    wrapper.owner->model=(void *)(uintptr_t)2;
    model_busy=1;
    assert(py_tflite_model_finalize(&wrapper)==mp_const_none);
    assert(owners && wrapper.owner==owners && owners->model);
    model_busy=0;
    py_libs_models_reset();
    assert(!owners);

    owner=py_libs_owner_new(4096);assert(model_workspace==4096);
    if(!setjmp(memory_error)){py_libs_owner_asset(owner,0,"weights");assert(0);}
    assert(asset_allocations==1 && !owner->assets[0]);
    psram_largest=32*1024;
    esp_vision_libs_asset_source_t asset=py_libs_owner_asset(owner,0,"weights");
    assert(asset_allocations==2 && asset.data==owner->assets[0]);
    if(!setjmp(memory_error)){py_libs_owner_load(owner,ESP_VISION_LIBS_TFLITE);assert(0);}
    assert(!owner->model && model_loads==0);
    assert(strstr(memory_error_text, "contiguous TFLite arena"));
    psram_largest=128*1024;
    fail_load=1;
    if(!setjmp(memory_error)){py_libs_owner_load(owner,ESP_VISION_LIBS_TFLITE);assert(0);}
    assert(!owner->model && owner->assets[0]==asset.data && model_loads==0);
    fail_load=0;
    py_libs_owner_load(owner,ESP_VISION_LIBS_TFLITE);
    assert(owner->model && model_loads==1);
    assert(py_libs_model_arena_available()==16*1024*1024-64*1024);
    py_libs_owner_t *peer=py_libs_owner_new(0);
    py_libs_owner_asset(peer,0,"weights");
    psram_largest=20*1024*1024;
    expected_arena_limit=16*1024*1024-64*1024;
    psram_free = 64 * 1024 - 1;
    if (!setjmp(memory_error)) {
        py_libs_owner_load(peer, ESP_VISION_LIBS_TFLITE);
        assert(0);
    }
    assert(!peer->model && strstr(memory_error_text, "PSRAM headroom"));
    psram_free = 20 * 1024 * 1024;
    // A resident peer and low internal DMA must not prevent a PSRAM-backed load.
    dma_reject_call = dma_calls + 1;
    py_libs_owner_load(peer,ESP_VISION_LIBS_TFLITE);
    assert(peer->model && !py_libs_model_arena_available());
    assert(dma_calls + 1 == dma_reject_call);
    dma_reject_call = 0;
    py_libs_owner_t *extra = py_libs_owner_new(0);
    if (!setjmp(memory_error)) {
        py_libs_owner_load(extra, ESP_VISION_LIBS_TFLITE);
        assert(0);
    }
    assert(!extra->model && strstr(memory_error_text, "Shared model arena budget"));
    assert(py_libs_owner_close(&extra) == ESP_VISION_LIBS_OK);
    assert(py_libs_owner_close(&owner)==ESP_VISION_LIBS_OK);
    assert(py_libs_model_arena_available()==64*1024);
    assert(py_libs_owner_close(&peer)==ESP_VISION_LIBS_OK && !owners);
    assert(py_libs_model_arena_available()==16*1024*1024 && !context_count);

    fail_psram_workspace=true;
    esp_vision_libs_context_t fallback=py_libs_create_context(4096,true);
    assert(fallback && esp_vision_libs_context_destroy(&fallback)==ESP_VISION_LIBS_OK);
    dma_reject_call=dma_calls+1;
    if(!setjmp(memory_error)){py_libs_create_context(4096,true);assert(0);}
    assert(!context_count && strstr(memory_error_text, "too little free internal DMA memory"));
    dma_reject_call=dma_calls+2;
    dma_rejection = ESP_VISION_MEMORY_DMA_HEADROOM_SMALL_BLOCK;
    if(!setjmp(memory_error)){py_libs_create_context(4096,true);assert(0);}
    assert(!context_count && strstr(memory_error_text, "too small a contiguous internal DMA block"));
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
    PY_LIBS_FILTER_WITH_WORKSPACE(filter, &owner, NULL, 1);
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

    def test_owner_cleanup_and_model_psram_policy(self):
        cc = shutil.which('cc')
        if not cc:
            self.skipTest('native C compiler unavailable')
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / 'py').mkdir()
            (path / 'py/obj.h').write_text('#pragma once\n')
            (path / 'py/nlr.h').write_text('#pragma once\ntypedef struct {void *previous;} nlr_jump_callback_node_t;\n')
            (path / 'esp_heap_caps.h').write_text('#pragma once\n#define MALLOC_CAP_8BIT (1U << 2)\n'
                                                  '#define MALLOC_CAP_INTERNAL (1U << 11)\n'
                                                  '#define MALLOC_CAP_SPIRAM (1U << 10)\n')
            source = (ROOT / 'modules/py_libs.c').read_text()
            context = ''.join(function(source, signature) for signature in (
                'static void py_libs_check_dma_headroom(',
                'static esp_vision_libs_context_t py_libs_create_context(',
                'esp_vision_libs_context_t py_libs_psram_context('))
            source = (ROOT / 'modules/py_libs_model.c').read_text()
            limits = '\n'.join(line for line in source.splitlines() if line.startswith('#define PY_LIBS_')) + '\n'
            selected = ''.join(function(source, signature) for signature in (
                'static size_t model_psram_available(',
                'size_t py_libs_model_arena_available(',
                'void py_libs_model_check_psram(',
                'py_libs_owner_t *py_libs_owner_new(',
                'esp_vision_libs_status_t py_libs_owner_close(',
                'static void owner_abort(',
                'void py_libs_owner_guard(',
                'esp_vision_libs_asset_source_t py_libs_owner_asset(',
                'void py_libs_owner_load(',
                'void py_libs_models_reset('))
            binding = (ROOT / 'modules/py_tflite.cpp').read_text()
            self.assertIn("MP_QSTR___del__), MP_ROM_PTR(&py_tflite_model_finalize_obj)", binding)
            self.assertIn("MP_QSTR_deinit),  MP_ROM_PTR(&py_tflite_model_deinit_obj)", binding)
            finalize = """
typedef void *mp_obj_t;
typedef struct { py_libs_owner_t *owner; } py_tflite_model_obj_t;
#define MP_OBJ_TO_PTR(p) (p)
#define mp_const_none NULL
""" + function(binding, "static mp_obj_t py_tflite_model_finalize(")
            (path / 'test.c').write_text(HARNESS + limits + context + selected + finalize + CASES)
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

    def test_p4_dma_headroom_checks_internal_dma_total_and_largest_block(self):
        cc = shutil.which('cc')
        if not cc:
            self.skipTest('native C compiler unavailable')
        source = (ROOT / 'platform/ev_memory.c').read_text()
        implementation = function(source, 'esp_vision_memory_dma_headroom_t esp_vision_memory_dma_headroom(')
        board = (ROOT / 'boards/ESP32_P4X_EYE/boardconfig.h').read_text()
        limits = '\n'.join(line for line in board.splitlines() if line.startswith('#define ESP_VISION_DMA_MIN_'))
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ev_memory.h"
#define MALLOC_CAP_INTERNAL (1U << 11)
#define MALLOC_CAP_DMA (1U << 3)
static size_t total, largest;
static size_t heap_caps_get_free_size(uint32_t caps) {
    assert(caps == (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
    return total;
}
static size_t heap_caps_get_largest_free_block(uint32_t caps) {
    assert(caps == (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
    return largest;
}
'''
        cases = r'''
int main(void) {
    total = ESP_VISION_DMA_MIN_FREE - 1;
    largest = ESP_VISION_DMA_MIN_LARGEST;
    assert(esp_vision_memory_dma_headroom() == ESP_VISION_MEMORY_DMA_HEADROOM_LOW_TOTAL);
    total = ESP_VISION_DMA_MIN_FREE;
    --largest;
    assert(esp_vision_memory_dma_headroom() == ESP_VISION_MEMORY_DMA_HEADROOM_SMALL_BLOCK);
    ++largest;
    assert(esp_vision_memory_dma_headroom() == ESP_VISION_MEMORY_DMA_HEADROOM_OK);
}
'''
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / 'esp_heap_caps.h').write_text('#pragma once\n')
            test = path / 'test.c'
            test.write_text(harness + limits + '\n' + implementation + cases)
            binary = path / 'test'
            result = subprocess.run([cc, '-std=c11', '-Wall', '-Wextra', '-Werror', str(test),
                                     '-I', str(path), '-I', str(ROOT / 'platform'),
                                     '-o', str(binary)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            result = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
