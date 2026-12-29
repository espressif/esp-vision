# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Fault-inject the actual TFLM adaptations without downloading the IDF registry."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest


class LowArena(unittest.TestCase):
    def test_allocation_failure_is_local_to_one_model(self):
        root = Path(__file__).resolve().parents[2]
        source = (root / 'components/esp_vision_libs/cmake/tflite_oom.cmake').read_text()
        replacements = dict((name, new) for new, name in re.findall(
            r'\[=\[(.*?)\]=\]\s+"([^"]+)"\)', source, re.S))

        def patch(name):
            return replacements[name].split('[=[')[-1]

        code = r"""
#include <cassert>
#include <cstdint>
#include <cstddef>
struct TfLiteBridgeBuiltinDataAllocator {};
struct MicroBuiltinDataAllocator : TfLiteBridgeBuiltinDataAllocator {
""" + patch("per-model failure state").split("explicit")[0] + r"""
};
struct Pool {
    uint8_t storage[16];
    uint8_t *AllocateTemp(size_t size, size_t) {
        return size && size <= sizeof(storage) ? storage : nullptr;
    }
};
struct MicroAllocator {
    Pool pool;
    Pool *non_persistent_buffer_allocator_ = &pool;
    bool model_is_allocating_ = true;
    MicroBuiltinDataAllocator builtin;
    TfLiteBridgeBuiltinDataAllocator *builtin_data_allocator_ = &builtin;
    TfLiteBridgeBuiltinDataAllocator *GetBuiltinDataAllocator() { return &builtin; }
    uint8_t *AllocateTempBuffer(size_t, size_t);
};
"""
        code += patch("private failure recording").split("MicroMemoryPlanner*")[0]
        code += patch("private failure query").split("TfLiteBridgeBuiltinDataAllocator* MicroAllocator::")[0]
        code += patch("temporary buffer allocation failure tracking")
        code += r"""
int main() {
    MicroAllocator first, other;
    assert(!first.AllocateTempBuffer(0, 1));
    assert(!evl_arena_allocation_failed(first));
    assert(!first.AllocateTempBuffer(17, 1));
    assert(evl_arena_allocation_failed(first));
    assert(first.AllocateTempBuffer(1, 1) && evl_arena_allocation_failed(first));
    assert(other.AllocateTempBuffer(16, 1) && !evl_arena_allocation_failed(other));
    other.model_is_allocating_ = false;
    assert(!other.AllocateTempBuffer(17, 1) && !evl_arena_allocation_failed(other));
    MicroAllocator retry;
    assert(retry.AllocateTempBuffer(16, 1) && !evl_arena_allocation_failed(retry));
}
"""
        self.assertIn('if (evl_arena_allocation_failed(allocator_))', replacements['post-prepare arena failure check'])
        with tempfile.TemporaryDirectory() as work:
            binary = Path(work) / 'test'
            subprocess.run(['c++', '-std=c++14', '-x', 'c++', '-', '-o', str(binary)],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True)
