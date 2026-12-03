/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright (C) 2013-2024 OpenMV, LLC.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 * Image library.
 */
#include "py/runtime.h"
#include "py/esp_vision_frame_gc.h"
#include "esp_vision_image_compat.h"
#include "omv_common.h"

void image_alloc(image_t *img, size_t size) {
    // Align the memory size to cache line.
    size = OMV_ALIGN_TO(size, OMV_CACHE_LINE_SIZE);
    // Allocate extra to align the pointer.
    img->_raw = m_malloc(size + OMV_CACHE_LINE_SIZE - 1);
    // Align the memory address to cache line.
    img->data = (void *) OMV_ALIGN_TO(img->_raw, OMV_CACHE_LINE_SIZE);
}

void image_alloc0(image_t *img, size_t size) {
    image_alloc(img, size);
    memset(img->data, 0, size);
}

size_t image_alloc_conversion(image_t *img, size_t size) {
    size = OMV_ALIGN_TO(size, OMV_CACHE_LINE_SIZE);
    img->data = img->_raw = m_malloc_esp_vision_frame(size, OMV_CACHE_LINE_SIZE);
    return size;
}

size_t image_line_size(image_t *ptr) {
    switch (ptr->pixfmt) {
        case PIXFORMAT_BINARY: {
            return IMAGE_BINARY_LINE_LEN_BYTES(ptr);
        }
        case PIXFORMAT_GRAYSCALE:
        case PIXFORMAT_BAYER_ANY: {
            // re-use
            return IMAGE_GRAYSCALE_LINE_LEN_BYTES(ptr);
        }
        case PIXFORMAT_RGB565:
        case PIXFORMAT_YUV_ANY: {
            // re-use
            return IMAGE_RGB565_LINE_LEN_BYTES(ptr);
        }
        default: {
            return 0;
        }
    }
}

size_t image_size(image_t *ptr) {
    switch (ptr->pixfmt) {
        case PIXFORMAT_BINARY: {
            return IMAGE_BINARY_LINE_LEN_BYTES(ptr) * ptr->h;
        }
        case PIXFORMAT_GRAYSCALE:
        case PIXFORMAT_BAYER_ANY: {
            // re-use
            return IMAGE_GRAYSCALE_LINE_LEN_BYTES(ptr) * ptr->h;
        }
        case PIXFORMAT_RGB565:
        case PIXFORMAT_YUV_ANY: {
            // re-use
            return IMAGE_RGB565_LINE_LEN_BYTES(ptr) * ptr->h;
        }
        case PIXFORMAT_COMPRESSED_ANY: {
            return ptr->size;
        }
        default: {
            return 0;
        }
    }
}
