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
 * Common data structures.
 */
#include "py/runtime.h"
#include "collections.h"
#include <string.h>

// Linked List
void list_init(list_t *ptr, size_t data_len) {
    ptr->head = NULL;
    ptr->tail = NULL;
    ptr->size = 0;
    ptr->data_len = data_len;
}

void list_copy(list_t *dst, list_t *src) {
    memcpy(dst, src, sizeof(list_t));
}

void list_free(list_t *ptr) {
    for (list_lnk_t *i = ptr->head; i; ) {
        list_lnk_t *j = i->next;
        m_free(i);
        i = j;
    }
}

void list_clear(list_t *ptr) {
    list_free(ptr);

    ptr->head = NULL;
    ptr->tail = NULL;
    ptr->size = 0;
}

size_t list_size(list_t *ptr) {
    return ptr->size;
}

static void list_link(list_t *dst, list_lnk_t *insert_before, list_lnk_t *lnk) {
    if (!dst->size) {
        lnk->next = NULL;
        lnk->prev = NULL;
        dst->head = lnk;
        dst->tail = lnk;
    } else if (dst->head == insert_before) {
        lnk->next = insert_before;
        lnk->prev = NULL;
        insert_before->prev = lnk;
        dst->head = lnk;
    } else if (!insert_before) {
        lnk->next = NULL;
        lnk->prev = dst->tail;
        dst->tail->next = lnk;
        dst->tail = lnk;
    } else {
        lnk->next = insert_before;
        lnk->prev = insert_before->prev;
        insert_before->prev->next = lnk;
        insert_before->prev = lnk;
    }

    dst->size += 1;
}

static void list_unlink(list_t *src, list_lnk_t *lnk) {
    if (src->head == lnk) {
        if (lnk->next) {
            lnk->next->prev = NULL;
        }
        src->head = lnk->next;
    } else if (src->tail == lnk) {
        if (lnk->prev) {
            lnk->prev->next = NULL;
        }
        src->tail = lnk->prev;
    } else {
        lnk->prev->next = lnk->next;
        lnk->next->prev = lnk->prev;
    }

    src->size -= 1;
}

void list_insert(list_t *ptr, list_lnk_t *lnk, void *data) {
    list_lnk_t *tmp = (list_lnk_t *) m_malloc(sizeof(list_lnk_t) + ptr->data_len);
    memcpy(tmp->data, data, ptr->data_len);
    list_link(ptr, lnk, tmp);
}

void list_push_front(list_t *ptr, void *data) {
    list_insert(ptr, ptr->head, data);
}

void list_push_back(list_t *ptr, void *data) {
    list_insert(ptr, NULL, data);
}

void list_remove(list_t *ptr, list_lnk_t *lnk, void *data) {
    if (data) {
        memcpy(data, lnk->data, ptr->data_len);
    }

    list_unlink(ptr, lnk);
    m_free(lnk);
}

void list_pop_front(list_t *ptr, void *data) {
    list_remove(ptr, ptr->head, data);
}

void list_pop_back(list_t *ptr, void *data) {
    list_remove(ptr, ptr->tail, data);
}

void list_move(list_t *dst, list_t *src, list_lnk_t *before, list_lnk_t *lnk) {
    list_unlink(src, lnk);
    list_link(dst, before, lnk);
}

void list_move_front(list_t *dst, list_t *src, list_lnk_t *lnk) {
    list_move(dst, src, dst->head, lnk);
}

void list_move_back(list_t *dst, list_t *src, list_lnk_t *lnk) {
    list_move(dst, src, NULL, lnk);
}
