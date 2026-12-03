/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once

namespace tflite {
class MicroAllocator;

// Implemented by the pinned micro_allocator.cc adaptation. Each model owns
// its latch through the builtin data allocator created by StartModelAllocation.
bool evl_arena_allocation_failed(MicroAllocator &allocator);
} // namespace tflite
