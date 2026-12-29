# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check aligned frame allocation and reclamation against the patched MicroPython GC."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]

CONFIG = """#include <stdint.h>
#include <alloca.h>
#define MICROPY_CONFIG_ROM_LEVEL (MICROPY_CONFIG_ROM_LEVEL_MINIMUM)
#define MICROPY_ENABLE_GC (1)
#define MICROPY_GC_SPLIT_HEAP (1)
#define MICROPY_GC_ALLOC_THRESHOLD (1)
#define MICROPY_GC_SPLIT_HEAP_AUTO (1)
#include <stdlib.h>
void *test_split(size_t size);
#define MP_PLAT_ALLOC_HEAP test_split
#define MICROPY_ENABLE_FINALISER (0)
#define MICROPY_KBD_EXCEPTION (0)
#define MP_STATE_PORT MP_STATE_VM
typedef long mp_off_t;
"""

CASES = """
#include <assert.h>
#include <string.h>
#include "py/gc.h"
#include "py/mpstate.h"
#include "py/esp_vision_frame_gc.h"

mp_state_ctx_t mp_state_ctx;

static _Alignas(64) unsigned char heap[128 * 1024];

static unsigned collections, splits;
static size_t available, expected_split;
static bool deny_split;

size_t gc_get_max_new_split(void) {
    return available;
}

void *test_split(size_t size) {
    ++splits;
    assert(size == expected_split);
    return deny_split ? NULL : malloc(size);
}

void gc_collect(void) {
    ++collections;
    gc_collect_start();
    gc_collect_end();
}

int main(void) {
    const size_t block = MICROPY_BYTES_PER_GC_BLOCK;
    for (size_t prefix = 1; prefix <= 4; ++prefix) {
        for (size_t n = 1; n <= 128; ++n) {
            for (unsigned live = 0; live <= 1; ++live) {
                gc_init(heap, heap + sizeof(heap));
                void *left = gc_alloc(prefix * block, 0);
                unsigned char *frame = gc_alloc_esp_vision_frame(n * block - 1, block);
                void *right = gc_alloc(9 * block, 0);
                assert(left && frame && right);
                assert(frame == (unsigned char *)left + prefix * block);
                assert(frame + n * block == right);
                assert(gc_nbytes(frame) == n * block);
                memset(frame, 0xa5, n * block);
                void *roots[] = {left, right, live ? frame : NULL};
                gc_collect_start();
                gc_collect_root(roots, 3);
                gc_collect_end();
                assert(gc_nbytes(left) == prefix * block);
                assert(gc_nbytes(frame) == (live ? n * block : 0));
                assert(gc_nbytes(right) == 9 * block);
                if (live) {
                    // A live frame at the high end of the heap must retain its last tail.
                    gc_collect_start();
                    gc_collect_root(roots + 2, 1);
                    gc_collect_end();
                    assert(gc_nbytes(frame) == n * block);
                    for (size_t i = 0; i < n * block; ++i) {
                        assert(frame[i] == 0xa5);
                    }
                } else {
                    assert(gc_alloc(n * block, 0) == frame);
                }
                gc_collect();
                gc_info_t info;
                gc_info(&info);
                assert(info.used == 0);
            }
        }
    }
    // The initial heap fits only one frame. On the second allocation the
    // opt-in policy can grow before GC, but must recover if growth fails.
    for (unsigned mode = 0; mode < 3; ++mode) {
        gc_init(heap, heap + 24 * 1024);
        expected_split = 66 * 1024;
        collections = splits = 0;
        available = mode == 1 ? 128 * 1024 : 256 * 1024;
        deny_split = mode == 2;
        const size_t bytes = 160 * 48 * 2;
        assert(gc_alloc_esp_vision_frame(bytes, 64));
        void *frame = gc_alloc_esp_vision_frame(bytes, 64);
        assert(frame && (uintptr_t)frame % 64 == 0 && gc_nbytes(frame) == bytes);
        #if ESP_VISION_GC_SMALL_FRAMES
        assert(splits == (mode != 1));
        assert(collections == (mode != 0));
        #else
        assert(splits == 0 && collections == 1);
        #endif
        gc_collect();
        assert(MP_STATE_MEM(area).next == NULL);
    }
    // Only the medium-frame profile may grow before collection for a
    // second 160x120 RGB565 thumbnail. Exercise low memory, allocation
    // failure, and an explicitly configured threshold as well.
    for (unsigned mode = 0; mode < 4; ++mode) {
        gc_init(heap, heap + 48 * 1024);
        const size_t bytes = 160 * 120 * 2;
        expected_split = 128 * 1024 + 128 * 1024 / 512 * 13;
        available = mode == 1 ? 2 * expected_split - 1 : 2 * expected_split;
        deny_split = mode == 2;
        collections = splits = 0;
        unsigned char *first = gc_alloc_esp_vision_frame(bytes, 32);
        assert(first && ((uintptr_t)first % 32) == 0);
        memset(first, 0x3c, bytes);
        if (mode == 3) {
            MP_STATE_MEM(gc_alloc_threshold) = 1;
        }
        void *second = gc_alloc_esp_vision_frame(bytes, 32);
        assert(second && ((uintptr_t)second % 32) == 0 && gc_nbytes(second) == bytes);
        #if ESP_VISION_GC_MEDIUM_FRAMES
        assert(splits == (mode == 0 || mode == 2));
        assert(collections == (mode != 0));
        if (mode == 0) {
            assert(first != second);
            for (size_t i = 0; i < bytes; ++i) {
                assert(first[i] == 0x3c);
            }
        }
        #else
        assert(splits == 0 && collections == 1);
        #endif
        gc_collect();
        assert(MP_STATE_MEM(area).next == NULL);
    }
    // Cross both ways between the initial pool and a non-contiguous split.
    gc_init(heap, heap + 12 * 1024);
    void **root = gc_alloc(2 * block, 0);
    void **last = gc_alloc(block, 0);
    void *extra = malloc(64 * 1024);
    assert(extra);
    gc_add(extra, (byte *)extra + 64 * 1024);
    void **child = gc_alloc(32 * 1024, 0);
    assert(root && last && child);
    memset(child, 0, 32 * 1024);
    root[0] = child;
    root[1] = (void *)(uintptr_t)0xf800f800;
    child[0] = (void *)(uintptr_t)0x07e007e0;
    child[32 * 1024 / sizeof(void *) - 1] = last;
    last[0] = root;
    void *roots[] = {root};
    gc_collect_start();
    gc_collect_root(roots, 1);
    gc_collect_end();
    assert(gc_nbytes(child) == 32 * 1024 && gc_nbytes(last) == block);
    gc_collect();
    assert(MP_STATE_MEM(area).next == NULL);
    return 0;
}
"""


class FrameGCTests(unittest.TestCase):
    def test_frame_and_neighbouring_allocations(self):
        compiler = shutil.which("cc")
        if not compiler:
            self.skipTest("native C compiler unavailable")
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            source = ROOT / "lib/micropython"
            (work / "py").mkdir()
            shutil.copy(source / "py/gc.c", work / "py")
            patch = ROOT / "overlay/patches/micropython-gc-frame.patch"
            subprocess.run(["git", "apply", "--no-index", "--include=py/gc.c", str(patch)], cwd=work, check=True)
            (work / "genhdr").mkdir()
            (work / "genhdr/qstrdefs.generated.h").write_text('QDEF0(MP_QSTRnull, 0, 0, "")\n')
            (work / "genhdr/root_pointers.h").touch()
            (work / "mpconfigport.h").write_text(CONFIG)
            (work / "frames.c").write_text(CASES)
            for profile in (None, "SMALL", "MEDIUM"):
                with self.subTest(profile=profile):
                    flags = ["-DESP_VISION_GC_BULK_TAILS=1", f"-DESP_VISION_GC_{profile}_FRAMES=1"] if profile else []
                    subprocess.run([
                        compiler, "-std=gnu11", "-O2", "-Wall", "-Werror", *flags,
                        "-ffunction-sections", "-Wl,--gc-sections",
                        "-I.", "-I" + str(source), "-I" + str(ROOT / "overlay/micropython"),
                        "frames.c", "py/gc.c", "-o", "frames",
                    ], cwd=work, check=True)
                    subprocess.run([str(work / "frames")], cwd=work, check=True)


if __name__ == "__main__":
    unittest.main()
