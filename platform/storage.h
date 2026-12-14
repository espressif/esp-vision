/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ESP_VISION_PLATFORM_STORAGE_H
#define ESP_VISION_PLATFORM_STORAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "storage_writer.h"
#include "storage_status.h"

#include "boardconfig.h"

#define ESP_VISION_STORAGE_FLASH_PATH "/flash"
#define ESP_VISION_STORAGE_FLASH_ALIAS "/flash"
#define ESP_VISION_STORAGE_FLASH_LABEL "ESP_FLASH"
#define ESP_VISION_STORAGE_SDCARD_LABEL "ESP_SDCARD"

/* Boards may defer either automatic mount while retaining storage.retry(). */
#ifndef ESP_VISION_STORAGE_AUTO_MOUNT_FLASH
#define ESP_VISION_STORAGE_AUTO_MOUNT_FLASH (1)
#endif
#ifndef ESP_VISION_STORAGE_AUTO_MOUNT_SD
#define ESP_VISION_STORAGE_AUTO_MOUNT_SD (1)
#endif

/* Explicit board policy: FR_NO_FILESYSTEM may contain damaged/foreign data.
 * Automatic mounts may erase it. storage.retry() always remains mount-only. */
#ifndef ESP_VISION_STORAGE_FLASH_FORMAT_IF_NO_FILESYSTEM
#define ESP_VISION_STORAGE_FLASH_FORMAT_IF_NO_FILESYSTEM (1)
#endif
#ifndef ESP_VISION_STORAGE_SD_FORMAT_IF_NO_FILESYSTEM
#define ESP_VISION_STORAGE_SD_FORMAT_IF_NO_FILESYSTEM (0)
#endif

/*
 * The board selects the IDF mount path. MicroPython and EV-MUX use the
 * same fixed public alias on every board, independently of the primary.
 */
#ifndef ESP_VISION_SDCARD_MOUNT_PATH
#define ESP_VISION_SDCARD_MOUNT_PATH "/sdcard"
#endif
#define ESP_VISION_STORAGE_SDCARD_PATH ESP_VISION_SDCARD_MOUNT_PATH
#define ESP_VISION_STORAGE_SDCARD_ALIAS "/sdcard"

#define ESP_VISION_STORAGE_BLOCK_SIZE (512U)

esp_err_t esp_vision_storage_init(void);
/* Automatic-mount default only: preserve nonempty labels and writer ownership.
 * Failure is diagnostic, never permission to format or abandon a mounted FAT. */
esp_err_t esp_vision_storage_set_default_label(esp_vision_storage_volume_t volume,
                                               const char *drive, const char *label);
/* The configured primary is applied when publishing mounts at VM startup.
 * VOLUME_COUNT from root_volume means the primary root is unavailable. */
esp_err_t esp_vision_storage_get_primary(esp_vision_storage_volume_t *volume);
esp_err_t esp_vision_storage_set_primary(esp_vision_storage_volume_t volume);
bool esp_vision_storage_python_ready(esp_vision_storage_volume_t volume);
esp_vision_storage_volume_t esp_vision_storage_root_volume(void);
bool esp_vision_storage_mount_micropython(void);
/* Skip leading dot components and resolve an explicit volume prefix.
 * VOLUME_COUNT means the caller should use its default root. */
esp_vision_storage_volume_t esp_vision_storage_path_volume(const char *path, const char **relative);

bool esp_vision_storage_flash_is_mounted(void);
bool esp_vision_storage_flash_is_present(void);
bool esp_vision_storage_sdcard_is_mounted(void);

void esp_vision_storage_get_status(esp_vision_storage_volume_t volume, esp_vision_storage_status_t *out);
/* Neither call resets the VM. Publish a newly mounted Python VFS with an
 * explicit soft reset after inspecting the returned operation result. */
esp_err_t esp_vision_storage_retry(esp_vision_storage_volume_t volume);
/* Recovery is limited to unmounted Flash, confirmed by the user. Legacy vfs,
 * SD, mounted volumes, open handles and quarantined writers are not erased. */
esp_err_t esp_vision_storage_format_flash(bool confirmed);

/*
 * The automatic path runs during Python VFS setup after the control transports
 * start, once per VM start when the board enables AUTO_MOUNT_SD. A later
 * insertion can be picked up on soft reset. Return ESP_OK when mounted,
 * otherwise the board-presence or IDF mount error.
 */
esp_err_t esp_vision_storage_sdcard_try_mount(void);
esp_err_t esp_vision_storage_sdcard_auto_mount(void);

uint32_t esp_vision_storage_flash_block_count(void);
esp_err_t esp_vision_storage_flash_read(uint32_t address, void *buffer, size_t len);
esp_err_t esp_vision_storage_flash_write(uint32_t address, const void *buffer, size_t len);
esp_err_t esp_vision_storage_flash_sync(void);

bool esp_vision_storage_sdcard_is_ready(void);
uint32_t esp_vision_storage_sdcard_block_count(void);
esp_err_t esp_vision_storage_sdcard_read(uint64_t address, void *buffer, size_t len);
esp_err_t esp_vision_storage_sdcard_write(uint64_t address, const void *buffer, size_t len);
esp_err_t esp_vision_storage_sdcard_sync(void);
/* Drop and recreate the MicroPython FAT view after an exclusive raw-block
 * writer handoff. Caller must first prove no VFS handles are open. */
esp_err_t esp_vision_storage_refresh_volume(esp_vision_storage_volume_t volume);
uint32_t esp_vision_storage_vfs_open_handle_count(esp_vision_storage_volume_t volume);

#endif /* ESP_VISION_PLATFORM_STORAGE_H */
