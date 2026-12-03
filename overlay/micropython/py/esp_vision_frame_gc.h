// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
#ifndef MICROPY_INCLUDED_PY_ESP_VISION_FRAME_GC_H
#define MICROPY_INCLUDED_PY_ESP_VISION_FRAME_GC_H

#include <stddef.h>
#include "py/obj.h"

// The returned frame begins at a GC allocation head. Any Python buffer
// alias that retains this pointer can therefore keep the frame alive.
void *gc_alloc_esp_vision_frame(size_t size, size_t alignment);
void *m_malloc_esp_vision_frame(size_t size, size_t alignment);

// A resizing operation detaches this bytearray from the image's pixel block.
mp_obj_t mp_obj_new_esp_vision_bytearray(size_t size, void *pixels);

#endif
