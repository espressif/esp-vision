/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "rom_vfs.h"
#include "esp_vfs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
/* ROM bytes stay mapped for app lifetime. The runtime's file loader makes its
 * own aligned owned copy; this VFS never writes or formats a physical volume. */
static struct {
    const native_rom_asset_t *asset;
    size_t offset;
} handles[8];
static SemaphoreHandle_t mutex;
static const native_rom_asset_t *find(const char *name)
{
    for (size_t i = 0; i < native_rom_asset_count; ++i)
        if (!strcmp(name, native_rom_assets[i].name)) {
            return &native_rom_assets[i];
        }
    return NULL;
}
static int open_rom(const char *name, int flags, int mode)
{
    (void)mode;
    if ((flags & O_ACCMODE) != O_RDONLY || (flags & (O_CREAT | O_TRUNC | O_APPEND))) {
        errno = EROFS;
        return -1;
    }
    const native_rom_asset_t *asset = find(name);
    if (!asset) {
        errno = ENOENT;
        return -1;
    }
    xSemaphoreTake(mutex, portMAX_DELAY);
    int fd = -1;
    for (int i = 0; i < 8; ++i) if (!handles[i].asset) {
            handles[i].asset = asset;
            handles[i].offset = 0;
            fd = i;
            break;
        }
    xSemaphoreGive(mutex);
    if (fd < 0) {
        errno = EMFILE;
    }
    return fd;
}
static ssize_t read_rom(int fd, void *data, size_t bytes)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (fd < 0 || fd >= 8 || !handles[fd].asset) {
        xSemaphoreGive(mutex);
        errno = EBADF;
        return -1;
    }
    const native_rom_asset_t *a = handles[fd].asset;
    size_t length = (size_t)(a->end - a->begin), left = length - handles[fd].offset;
    if (bytes > left) {
        bytes = left;
    }
    memcpy(data, a->begin + handles[fd].offset, bytes);
    handles[fd].offset += bytes;
    xSemaphoreGive(mutex);
    return (ssize_t)bytes;
}
static off_t seek_rom(int fd, off_t offset, int mode)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (fd < 0 || fd >= 8 || !handles[fd].asset) {
        xSemaphoreGive(mutex);
        errno = EBADF;
        return -1;
    }
    int64_t length = handles[fd].asset->end - handles[fd].asset->begin;
    int64_t base = mode == SEEK_SET ? 0 : mode == SEEK_CUR ? (int64_t)handles[fd].offset : mode == SEEK_END ? length : -1;
    int64_t position = base + (int64_t)offset;
    if (base < 0 || position < 0 || position > length) {
        xSemaphoreGive(mutex);
        errno = EINVAL;
        return -1;
    }
    handles[fd].offset = (size_t)position;
    xSemaphoreGive(mutex);
    return (off_t)position;
}
static int close_rom(int fd)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (fd < 0 || fd >= 8 || !handles[fd].asset) {
        xSemaphoreGive(mutex);
        errno = EBADF;
        return -1;
    }
    handles[fd].asset = NULL;
    xSemaphoreGive(mutex);
    return 0;
}
static int stat_asset(const native_rom_asset_t *a, struct stat *s)
{
    if (!a) {
        errno = ENOENT;
        return -1;
    }
    memset(s, 0, sizeof(*s));
    s->st_mode = S_IFREG | 0444;
    s->st_size = a->end - a->begin;
    return 0;
}
static int stat_rom(const char *name, struct stat *s)
{
    return stat_asset(find(name), s);
}
static int fstat_rom(int fd, struct stat *s)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    int result = (fd < 0 || fd >= 8 || !handles[fd].asset) ? -1 : stat_asset(handles[fd].asset, s);
    if (result < 0) {
        errno = EBADF;
    }
    xSemaphoreGive(mutex);
    return result;
}
esp_err_t native_rom_vfs_register(void)
{
    mutex = xSemaphoreCreateMutex();
    if (!mutex) {
        return ESP_ERR_NO_MEM;
    }
    const esp_vfs_t vfs = {.flags = ESP_VFS_FLAG_DEFAULT, .open = open_rom, .read = read_rom,
                           .lseek = seek_rom, .close = close_rom, .stat = stat_rom, .fstat = fstat_rom
                          };
    esp_err_t error = esp_vfs_register("/models", &vfs, NULL);
    if (error != ESP_OK) {
        vSemaphoreDelete(mutex);
        mutex = NULL;
    }
    return error;
}
esp_err_t native_rom_vfs_unregister(void)
{
    for (int i = 0; i < 8; ++i)if (handles[i].asset) {
            return ESP_ERR_INVALID_STATE;
        }
    esp_err_t error = esp_vfs_unregister("/models");
    if (error == ESP_OK) {
        vSemaphoreDelete(mutex);
        mutex = NULL;
    }
    return error;
}
