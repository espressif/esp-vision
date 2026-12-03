/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_NATIVE_FILE_UTILS_H
#define EVL_NATIVE_FILE_UTILS_H
#include "evl_imlib_platform.h"
#include <string.h>
typedef struct evl_memory_file {
    const uint8_t *input;
    uint8_t *output;
    size_t length, capacity, position;
    struct evl_memory_file *owner;
} file_t;

typedef struct {
    int unused;
} file_guard_t;
#define FA_READ 1
#define FA_OPEN_EXISTING 2
#define FA_WRITE 4
#define FA_CREATE_ALWAYS 8
static inline void file_guard_begin(file_guard_t *guard, file_t *file)
{
    (void)guard;
    (void)file;
}
static inline void file_open(file_t *file, const char *path, bool buffered, int flags)
{
    (void)buffered;
    (void)flags;
    *file = *(const file_t *)path;
    file->owner = (file_t *)path;
    file->position = 0;
}
static inline void file_close(file_t *file)
{
    if (file->owner) {
        file->owner->position = file->position;
    }
}
static inline size_t file_tell(file_t *file)
{
    return file->position;
}
static inline size_t file_size(file_t *file)
{
    return file->length;
}
static inline void file_raise_corrupted(file_t *file)
{
    (void)file;
    evl_native_fail(ESP_VISION_LIBS_BACKEND_ERROR);
}
static inline void file_raise_format(file_t *file)
{
    (void)file;
    evl_native_fail(ESP_VISION_LIBS_UNSUPPORTED);
}
static inline void file_read(file_t *file, void *out, size_t length)
{
    if (file->position > file->length || length > file->length - file->position) {
        file_raise_corrupted(file);
    }
    if (out) {
        memcpy(out, file->input + file->position, length);
    }
    file->position += length;
}
static inline void file_read_check(file_t *file, const void *expected, size_t length)
{
    if (file->position > file->length || length > file->length - file->position || memcmp(file->input + file->position, expected, length)) {
        file_raise_corrupted(file);
    }
    file->position += length;
}
static inline void file_write(file_t *file, const void *data, size_t length)
{
    if (length > SIZE_MAX - file->position) {
        evl_native_fail(ESP_VISION_LIBS_BACKEND_ERROR);
    }
    if (file->output) {
        if (file->position > file->capacity || length > file->capacity - file->position) {
            evl_native_fail(ESP_VISION_LIBS_BUFFER_TOO_SMALL);
        }
        memcpy(file->output + file->position, data, length);
    }
    file->position += length;
}
static inline void file_write_byte(file_t *file, uint8_t value)
{
    file_write(file, &value, 1);
}
static inline void file_write_short(file_t *file, uint16_t value)
{
    uint8_t b[2] = {value, value >> 8};
    file_write(file, b, 2);
}
static inline void file_write_long(file_t *file, uint32_t value)
{
    uint8_t b[4] = {value, value >> 8, value >> 16, value >> 24};
    file_write(file, b, 4);
}
#endif
