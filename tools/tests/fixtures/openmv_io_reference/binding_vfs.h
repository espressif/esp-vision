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
 * Image Python module.
 */

/* Test-only legacy VFS caller; never compiled into firmware. */
typedef struct {
    nlr_jump_callback_node_t callback;
    bool fb_marked;
    bool umm_marked;
} py_image_alloc_cleanup_t;

static void py_image_alloc_cleanup(void *ctx_in) {
    py_image_alloc_cleanup_t *ctx = ctx_in;
    if (ctx->umm_marked) {
        umm_alloc_free_till_mark();
        ctx->umm_marked = false;
    }
    if (ctx->fb_marked) {
        fb_alloc_free_till_mark();
        ctx->fb_marked = false;
    }
}
static void py_image_alloc_cleanup_begin(py_image_alloc_cleanup_t *ctx, bool track_umm) {
    ctx->fb_marked = false;
    ctx->umm_marked = false;
    nlr_push_jump_callback(&ctx->callback, py_image_alloc_cleanup);

    fb_alloc_mark();
    ctx->fb_marked = true;
    if (track_umm) {
        umm_alloc_mark();
        ctx->umm_marked = true;
    }
}
/* Expand in the caller scope so the NLR cleanup node stays live. */
#define LEGACY_CONSTRUCTOR_GEOMETRY \
        file_t fp = {0}; \
        img_read_settings_t rs; \
 \
 \
        py_image_alloc_cleanup_t cleanup; \
        py_image_alloc_cleanup_begin(&cleanup, false); \
        file_guard_t guard; \
        file_guard_begin(&guard, &fp); \
        imlib_read_geometry(&fp, &image, path, &rs); \
        file_close(&fp); \
        nlr_pop_jump_callback(false);
