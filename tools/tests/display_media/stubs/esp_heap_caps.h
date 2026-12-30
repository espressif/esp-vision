/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef MEDIA_TEST_ESP_HEAP_CAPS_H
#define MEDIA_TEST_ESP_HEAP_CAPS_H

#include <stddef.h>
#include <stdint.h>

#define MALLOC_CAP_8BIT (1U << 0)
#define MALLOC_CAP_INTERNAL (1U << 1)
#define MALLOC_CAP_SPIRAM (1U << 2)
#define MALLOC_CAP_DMA (1U << 3)
#define MALLOC_CAP_DEFAULT (MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL)

void *heap_caps_aligned_alloc(size_t alignment, size_t size, uint32_t capabilities);
void *heap_caps_malloc(size_t size, uint32_t capabilities);
void *heap_caps_calloc(size_t count, size_t size, uint32_t capabilities);
size_t heap_caps_get_free_size(uint32_t capabilities);
void heap_caps_free(void *pointer);

#endif
