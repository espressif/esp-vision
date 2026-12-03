/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_PNG_STREAM_H
#define EVL_PNG_STREAM_H
#include "esp_vision_libs_context.h"

typedef struct {
    esp_vision_libs_bytes_view_t input;
    size_t offset, chunk_start, chunk_size, chunk_sent;
    uint32_t crc;
    bool signature_sent, seen_idat, after_idat, end_seen;
} evl_png_stream_t;

/* Forward only decoding-relevant chunks; discard ancillary data in place and
 * verify its CRC without allocating a buffer proportional to chunk length.
 * Call only after preflight. A successful finish proves IEND and no tail. */
void evl_png_stream_init(evl_png_stream_t *stream, esp_vision_libs_bytes_view_t encoded);
esp_vision_libs_status_t evl_png_stream_read(evl_png_stream_t *stream, uint8_t *out, size_t size);
esp_vision_libs_status_t evl_png_stream_finish(const evl_png_stream_t *stream);
#endif
