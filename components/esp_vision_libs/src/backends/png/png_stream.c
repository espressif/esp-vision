/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "png_stream.h"
#include <string.h>

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static uint32_t update_crc(uint32_t crc, const uint8_t *p, size_t n)
{
    while (n--) {
        crc ^= *p++;
        for (unsigned i = 0; i < 8; ++i) {
            crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & (0U - (crc & 1U)));
        }
    }
    return crc;
}
static bool type_is(const uint8_t *type, const char *name)
{
    return memcmp(type, name, 4) == 0;
}
static bool letter(uint8_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
static esp_vision_libs_status_t next_chunk(evl_png_stream_t *s)
{
    const uint8_t *data = s->input.data;
    size_t n = s->input.size_bytes;
    while (true) {
        if (s->end_seen || s->offset > n || n - s->offset < 12) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        const uint8_t *chunk = data + s->offset;
        uint32_t length = be32(chunk);
        if (length > INT32_MAX || (size_t)length > n - s->offset - 12) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        const uint8_t *type = chunk + 4;
        if (!letter(type[0]) || !letter(type[1]) || !letter(type[2]) || !letter(type[3]) || (type[2] & 0x20)) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        bool idat = type_is(type, "IDAT");
        if (idat && s->after_idat) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        if (idat) {
            s->seen_idat = true;
        } else if (s->seen_idat) {
            s->after_idat = true;
        }
        bool keep = type_is(type, "IHDR") || type_is(type, "PLTE") || idat ||
                    type_is(type, "IEND") || type_is(type, "tRNS");
        if (!keep) {
            uint32_t crc = update_crc(UINT32_MAX, type, (size_t)length + 4) ^ UINT32_MAX;
            if (crc != be32(type + 4 + length)) {
                return ESP_VISION_LIBS_BACKEND_ERROR;
            }
            if (!(type[0] & 0x20)) {
                return ESP_VISION_LIBS_UNSUPPORTED;
            }
            s->offset += (size_t)length + 12;
            continue;
        }
        s->chunk_start = s->offset;
        s->chunk_size = (size_t)length + 12;
        s->chunk_sent = 0;
        s->crc = UINT32_MAX;
        return ESP_VISION_LIBS_OK;
    }
}
void evl_png_stream_init(evl_png_stream_t *s, esp_vision_libs_bytes_view_t encoded)
{
    *s = (evl_png_stream_t) {
        .input = encoded
    };
}
esp_vision_libs_status_t evl_png_stream_read(evl_png_stream_t *s, uint8_t *out, size_t size)
{
    if (!s || (size && !out) || !s->input.data || s->input.size_bytes < 8) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!s->signature_sent && size) {
        /* Preserve partial reads of the fixed signature in offset. */
        size_t count = 8 - s->offset;
        if (count > size) {
            count = size;
        }
        memcpy(out, s->input.data + s->offset, count);
        s->offset += count;
        s->signature_sent = s->offset == 8;
        out += count;
        size -= count;
    }
    while (size) {
        if (!s->chunk_size) {
            esp_vision_libs_status_t status = next_chunk(s);
            if (status != ESP_VISION_LIBS_OK) {
                return status;
            }
        }
        const uint8_t *chunk = s->input.data + s->chunk_start;
        size_t crc_pos = s->chunk_size - 4;
        size_t stop = s->chunk_sent < 4 ? 4 : s->chunk_sent < crc_pos ? crc_pos : s->chunk_size;
        size_t count = stop - s->chunk_sent;
        if (count > size) {
            count = size;
        }
        if (s->chunk_sent >= 4 && s->chunk_sent < crc_pos) {
            s->crc = update_crc(s->crc, chunk + s->chunk_sent, count);
        }
        if (s->chunk_sent == crc_pos && (s->crc ^ UINT32_MAX) != be32(chunk + crc_pos)) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        memcpy(out, chunk + s->chunk_sent, count);
        s->chunk_sent += count;
        out += count;
        size -= count;
        if (s->chunk_sent == s->chunk_size) {
            s->end_seen = type_is(chunk + 4, "IEND");
            s->offset += s->chunk_size;
            s->chunk_size = 0;
        }
    }
    return ESP_VISION_LIBS_OK;
}
esp_vision_libs_status_t evl_png_stream_finish(const evl_png_stream_t *s)
{
    return s && s->end_seen && !s->chunk_size && s->offset == s->input.size_bytes ?
           ESP_VISION_LIBS_OK : ESP_VISION_LIBS_BACKEND_ERROR;
}
