/*
 * SPDX-License-Identifier: MIT
 *
 * Heap-backed fb_alloc compatibility layer for the ESP32 OpenMV port.
 */

#include <string.h>

#include "esp_heap_caps.h"
#include "py/runtime.h"

#include "fb_alloc.h"
#include "omv_common.h"
#include "ev_memory.h"

typedef struct _esp_vision_fb_alloc_node_t {
    struct _esp_vision_fb_alloc_node_t *prev;
    void *raw_ptr;
    void *ptr;
    uint32_t size;
    uint8_t mark;
    uint8_t permanent;
} esp_vision_fb_alloc_node_t;

static esp_vision_fb_alloc_node_t *esp_vision_fb_alloc_head = NULL;

static void *esp_vision_fb_raw_alloc(size_t size, int hints) {
    if (hints & FB_ALLOC_PREFER_INTERNAL) {
        return esp_vision_memory_malloc_preferred(size,
                                                  MALLOC_CAP_8BIT,
                                                  ESP_VISION_MEMORY_PREFER_INTERNAL);
    } else if (hints & FB_ALLOC_PREFER_SIZE) {
        return esp_vision_memory_malloc_preferred(size,
                                                  MALLOC_CAP_8BIT,
                                                  ESP_VISION_MEMORY_PREFER_SPIRAM);
    }

    return esp_vision_memory_malloc(size, MALLOC_CAP_8BIT);
}

static size_t esp_vision_fb_largest_free_block_with_caps(uint32_t caps) {
    return heap_caps_get_largest_free_block(caps);
}

static size_t esp_vision_fb_largest_free_block(int hints) {
    size_t preferred = 0;
    size_t fallback = 0;

    if (hints & FB_ALLOC_PREFER_INTERNAL) {
        preferred = esp_vision_fb_largest_free_block_with_caps(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        fallback = esp_vision_fb_largest_free_block_with_caps(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    } else if (hints & FB_ALLOC_PREFER_SIZE) {
        preferred = esp_vision_fb_largest_free_block_with_caps(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        fallback = esp_vision_fb_largest_free_block_with_caps(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    } else {
        preferred = esp_vision_fb_largest_free_block_with_caps(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        fallback = esp_vision_fb_largest_free_block_with_caps(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }

    size_t largest = preferred > fallback ? preferred : fallback;
    if (largest == 0) {
        largest = esp_vision_fb_largest_free_block_with_caps(MALLOC_CAP_8BIT);
    }

    return largest;
}

static NORETURN void esp_vision_fb_alloc_oom(void) {
    mp_raise_msg(&mp_type_MemoryError, MP_ERROR_TEXT("Out of fast frame buffer stack memory"));
}

static esp_vision_fb_alloc_node_t *esp_vision_fb_alloc_node(void) {
    // GC does not trace this static chain. Native nodes also remain valid when
    // fb_alloc_init0() releases buffers after the VM heap has been rebuilt.
    esp_vision_fb_alloc_node_t *node = esp_vision_memory_malloc_preferred(sizeof(*node),
                                                                  MALLOC_CAP_8BIT,
                                                                  ESP_VISION_MEMORY_PREFER_INTERNAL);
    if (node == NULL) {
        esp_vision_fb_alloc_oom();
    }
    return node;
}

char *fb_alloc_sp() {
    return NULL;
}

void fb_alloc_fail() {
    esp_vision_fb_alloc_oom();
}

void fb_alloc_init0() {
    fb_free_all();
}

uint32_t fb_avail() {
    size_t largest = esp_vision_fb_largest_free_block(FB_ALLOC_PREFER_SIZE);
    if (largest <= OMV_ALLOC_ALIGNMENT) {
        return 0;
    }
    return largest - OMV_ALLOC_ALIGNMENT;
}

void fb_alloc_mark() {
    esp_vision_fb_alloc_node_t *node = esp_vision_fb_alloc_node();
    node->prev = esp_vision_fb_alloc_head;
    node->raw_ptr = NULL;
    node->ptr = NULL;
    node->size = 0;
    node->mark = 1;
    node->permanent = 0;
    esp_vision_fb_alloc_head = node;
}

static void esp_vision_fb_alloc_pop_until_mark(bool free_permanent) {
    while (esp_vision_fb_alloc_head != NULL) {
        esp_vision_fb_alloc_node_t *node = esp_vision_fb_alloc_head;
        // ImageIO makes the data node permanent, not the preceding scope mark.
        // Ordinary scope cleanup must retain both the node and its buffer.
        if (node->permanent && !free_permanent) {
            return;
        }
        esp_vision_fb_alloc_head = node->prev;

        if (node->raw_ptr != NULL) {
            heap_caps_free(node->raw_ptr);
        }

        bool stop = node->mark;

        heap_caps_free(node);

        if (stop) {
            return;
        }
    }
}

void fb_alloc_free_till_mark() {
    esp_vision_fb_alloc_pop_until_mark(false);
}

void fb_alloc_mark_permanent() {
    if (esp_vision_fb_alloc_head != NULL) {
        esp_vision_fb_alloc_head->permanent = 1;
    }
}

void fb_alloc_free_till_mark_past_mark_permanent() {
    esp_vision_fb_alloc_pop_until_mark(true);
}

void *fb_alloc(uint32_t size, int hints) {
    if (size == 0) {
        return NULL;
    }

    esp_vision_fb_alloc_node_t *node = esp_vision_fb_alloc_node();
    uint32_t alloc_size = OMV_ALIGN_TO(size, OMV_ALLOC_ALIGNMENT);
    alloc_size += OMV_ALLOC_ALIGNMENT - 1;
    node->prev = esp_vision_fb_alloc_head;

    node->raw_ptr = esp_vision_fb_raw_alloc(alloc_size, hints);
    node->ptr = node->raw_ptr;
    node->size = size;
    node->mark = 0;
    node->permanent = 0;

    if (node->raw_ptr == NULL) {
        heap_caps_free(node);
        esp_vision_fb_alloc_oom();
    }

    uintptr_t aligned = OMV_ALIGN_TO((uintptr_t) node->raw_ptr, OMV_ALLOC_ALIGNMENT);
    node->ptr = (void *) aligned;

    esp_vision_fb_alloc_head = node;
    return node->ptr;
}

void *fb_alloc0(uint32_t size, int hints) {
    void *mem = fb_alloc(size, hints);
    if (mem != NULL) {
        memset(mem, 0, size);
    }
    return mem;
}

void *fb_alloc_all(uint32_t *size, int hints) {
    size_t largest = esp_vision_fb_largest_free_block(hints);
    size_t reserve = 32 * 1024;

    if (largest <= (reserve + OMV_ALLOC_ALIGNMENT)) {
        *size = 0;
        return NULL;
    }

    size_t request = largest - reserve;
    request = OMV_ALIGN_TO(request, OMV_ALLOC_ALIGNMENT);

    while (request >= OMV_ALLOC_ALIGNMENT) {
        void *mem = fb_alloc(request, hints);
        if (mem != NULL) {
            *size = request;
            return mem;
        }
        request -= OMV_ALLOC_ALIGNMENT;
    }

    *size = 0;
    return NULL;
}

void *fb_alloc0_all(uint32_t *size, int hints) {
    void *mem = fb_alloc_all(size, hints);
    if ((mem != NULL) && (*size != 0)) {
        memset(mem, 0, *size);
    }
    return mem;
}

void fb_free() {
    if (esp_vision_fb_alloc_head == NULL) {
        return;
    }

    esp_vision_fb_alloc_node_t *node = esp_vision_fb_alloc_head;
    esp_vision_fb_alloc_head = node->prev;
    if (node->raw_ptr != NULL) {
        heap_caps_free(node->raw_ptr);
    }
    heap_caps_free(node);
}

void fb_free_buffer(void *ptr) {
    if (ptr == NULL) {
        return;
    }
    esp_vision_fb_alloc_node_t **link = &esp_vision_fb_alloc_head;
    while (*link != NULL) {
        esp_vision_fb_alloc_node_t *node = *link;
        if (node->ptr == ptr && !node->mark && !node->permanent) {
            *link = node->prev;
            heap_caps_free(node->raw_ptr);
            heap_caps_free(node);
            return;
        }
        link = &node->prev;
    }
}

void fb_free_all() {
    while (esp_vision_fb_alloc_head != NULL) {
        fb_free();
    }
}
