/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <assert.h>
#include <string.h>
#include "storage.h"
#include "esp_partition.h"
#include "nvs.h"

#define SOC_SDMMC_HOST_SUPPORTED 1
#define MICROPY_HW_ENABLE_SDCARD 1
#define ESP_PARTITION_SUBTYPE_ANY 0xff
#define ESP_ERR_NOT_FOUND 0x107
#define pdTRUE 1
#define portENTER_CRITICAL(lock) ((void)(lock))
#define portEXIT_CRITICAL(lock) ((void)(lock))
#define ESP_LOGE(...) ((void)0)
#define PRIMARY_NAMESPACE "ev_storage"
#define PRIMARY_KEY "primary"
#define ESP_LOGW(...) ((void)0)

static void *s_flash_mutex, *s_sdcard_mutex, *s_recovery_lock;
static bool s_initialized, s_flash_mounted, s_sdcard_mounted;
static int s_recovery_lock_buffer, s_status_mux;
static esp_vision_storage_status_t s_flash_status;
static const esp_partition_t *s_flash_partition;
static esp_err_t s_sdcard_error;
static int s_sdcard_fatfs_result = -1;
static esp_vision_storage_state_t s_sdcard_mount_state = ESP_VISION_STORAGE_UNAVAILABLE;
static const esp_partition_t partition = {
    .address = 0x710000, .size = 0x8f0000,
    .type = ESP_PARTITION_TYPE_DATA, .subtype = ESP_PARTITION_SUBTYPE_DATA_FAT, .label = "ffat",
};
static unsigned allocation, fail_allocation, flash_calls, sd_calls, bridges;
static bool flash_present, sd_present;
static esp_err_t flash_result, sd_result;
static bool flash_policy, sd_policy;
static const char *mount_paths[3], *base_paths[3];
static const char s_flash_drive[] = "0:", s_sdcard_drive[] = "1:";
static esp_vision_storage_volume_t active_primary, denied_volume;
static bool selection_stored, fail_root_mount;
static uint8_t stored_primary, pending_primary;
static esp_err_t nvs_read_error, nvs_commit_error;
static unsigned commits;

esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *handle)
{
    assert(strcmp(name, PRIMARY_NAMESPACE) == 0);
    *handle = mode;
    if (mode == NVS_READONLY && nvs_read_error != ESP_OK) {
        return nvs_read_error;
    }
    return mode == NVS_READONLY && !selection_stored ? ESP_ERR_NVS_NOT_FOUND : ESP_OK;
}

esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *value)
{
    assert(handle == NVS_READONLY && strcmp(key, PRIMARY_KEY) == 0);
    *value = stored_primary;
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value)
{
    assert(handle == NVS_READWRITE && strcmp(key, PRIMARY_KEY) == 0);
    pending_primary = value;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    assert(handle == NVS_READWRITE);
    if (nvs_commit_error == ESP_OK) {
        stored_primary = pending_primary;
        selection_stored = true;
        ++commits;
    }
    return nvs_commit_error;
}

void nvs_close(nvs_handle_t handle)
{
    assert(handle == NVS_READONLY || handle == NVS_READWRITE);
}

bool esp_vision_msc_writer_python_io_allowed(esp_vision_storage_volume_t volume)
{
    return volume != denied_volume;
}

esp_err_t esp_vision_msc_writer_status(esp_vision_storage_volume_t volume,
                                       esp_vision_storage_writer_status_t *status)
{
    status->reason = volume == denied_volume ? "WRITER_HANDOFF_UNCERTAIN" : NULL;
    return ESP_OK;
}

static void esp_vision_storage_set_root_volume(esp_vision_storage_volume_t volume)
{
    active_primary = volume;
}

esp_err_t esp_vision_storage_set_default_label(esp_vision_storage_volume_t volume,
                                               const char *drive, const char *label)
{
    assert(strcmp(drive, volume == ESP_VISION_STORAGE_VOLUME_FLASH ? "0:" : "1:") == 0);
    assert(strcmp(label, volume == ESP_VISION_STORAGE_VOLUME_FLASH ? "ESP_FLASH" : "ESP_SDCARD") == 0);
    return ESP_OK;
}

static void *xSemaphoreCreateMutexStatic(void *buffer)
{
    return buffer;
}

static void *xSemaphoreCreateMutex(void)
{
    return ++allocation == fail_allocation ? NULL : &allocation;
}

static int xSemaphoreTake(void *lock, unsigned timeout)
{
    assert(lock == s_recovery_lock && timeout == 0);
    return pdTRUE;
}

static void xSemaphoreGive(void *lock)
{
    assert(lock == s_recovery_lock);
}

static const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label)
{
    assert(type == ESP_PARTITION_TYPE_DATA && subtype == ESP_PARTITION_SUBTYPE_ANY);
    return flash_present && strcmp(label, "ffat") == 0 ? &partition : NULL;
}

bool esp_vision_sdcard_is_present(void)
{
    return sd_present;
}

bool esp_vision_storage_flash_is_mounted(void)
{
    return s_flash_mounted;
}

bool esp_vision_storage_sdcard_is_mounted(void)
{
    return s_sdcard_mounted;
}

static esp_err_t esp_vision_storage_register_flash_vfs(bool format, bool automatic)
{
    assert(!format && s_flash_mutex != NULL);
    flash_calls++;
    flash_policy = automatic;
    if (!flash_present) {
        return ESP_ERR_NOT_FOUND;
    }
    s_flash_mounted = flash_result == ESP_OK;
    s_flash_status.error = flash_result;
    s_flash_status.state = s_flash_mounted ? ESP_VISION_STORAGE_READY : ESP_VISION_STORAGE_IO_ERROR;
    s_flash_status.mounted = s_flash_mounted;
    return flash_result;
}

static esp_err_t esp_vision_storage_mount_sdcard(bool automatic)
{
    assert(s_sdcard_mutex != NULL);
    sd_calls++;
    sd_policy = automatic;
    if (!sd_present) {
        return ESP_ERR_NOT_FOUND;
    }
    s_sdcard_mounted = sd_result == ESP_OK;
    return sd_result;
}

static bool esp_vision_storage_mount_volume(const char *base, const char *mount)
{
    if (fail_root_mount && strcmp(mount, "/") == 0) {
        return false;
    }
    assert(bridges < 3);
    base_paths[bridges] = base;
    mount_paths[bridges++] = mount;
    return true;
}

/* PRODUCTION_FUNCTIONS */

static void reset(void)
{
    allocation = fail_allocation = flash_calls = sd_calls = bridges = 0;
    s_initialized = s_flash_mounted = s_sdcard_mounted = false;
    s_flash_mutex = s_sdcard_mutex = NULL;
    flash_present = sd_present = true;
    flash_result = sd_result = ESP_OK;
    flash_policy = sd_policy = false;
    s_sdcard_error = ESP_ERR_NOT_FOUND;
    denied_volume = active_primary = ESP_VISION_STORAGE_VOLUME_COUNT;
    selection_stored = fail_root_mount = false;
    nvs_read_error = nvs_commit_error = ESP_OK;
    commits = 0;
}

static void test_primary_selection(void)
{
    esp_vision_storage_volume_t primary;
    reset();
    sd_present = false;
    assert(esp_vision_storage_init() == ESP_OK);
    assert(esp_vision_storage_retry(ESP_VISION_STORAGE_VOLUME_FLASH) == ESP_OK);
    assert(esp_vision_storage_get_primary(&primary) == ESP_OK);
    assert(primary == ESP_VISION_STORAGE_VOLUME_FLASH && commits == 0);
    assert(esp_vision_storage_mount_micropython());
    assert(active_primary == ESP_VISION_STORAGE_VOLUME_FLASH && bridges == 2);

    assert(esp_vision_storage_set_primary(ESP_VISION_STORAGE_VOLUME_SD) == ESP_OK);
    assert(active_primary == ESP_VISION_STORAGE_VOLUME_FLASH && commits == 1);
    assert(esp_vision_storage_set_primary(ESP_VISION_STORAGE_VOLUME_SD) == ESP_OK);
    assert(commits == 1);
    bridges = 0;
    assert(!esp_vision_storage_mount_micropython());
    assert(active_primary == ESP_VISION_STORAGE_VOLUME_COUNT);
    assert(bridges == 1 && strcmp(mount_paths[0], "/flash") == 0);

    sd_present = true;
    assert(esp_vision_storage_retry(ESP_VISION_STORAGE_VOLUME_SD) == ESP_OK);
    bridges = 0;
    assert(esp_vision_storage_mount_micropython());
    assert(active_primary == ESP_VISION_STORAGE_VOLUME_SD && bridges == 3);
    assert(strcmp(mount_paths[0], "/") == 0 && strcmp(base_paths[0], "/sdcard") == 0);
    assert(strcmp(mount_paths[1], "/flash") == 0 && strcmp(mount_paths[2], "/sdcard") == 0);

    denied_volume = ESP_VISION_STORAGE_VOLUME_SD;
    bridges = 0;
    assert(!esp_vision_storage_mount_micropython());
    assert(active_primary == ESP_VISION_STORAGE_VOLUME_COUNT && bridges == 2);
    assert(!esp_vision_storage_python_ready(ESP_VISION_STORAGE_VOLUME_SD));
    assert(esp_vision_storage_python_ready(ESP_VISION_STORAGE_VOLUME_FLASH));
    denied_volume = ESP_VISION_STORAGE_VOLUME_COUNT;

    nvs_commit_error = ESP_FAIL;
    assert(esp_vision_storage_set_primary(ESP_VISION_STORAGE_VOLUME_FLASH) == ESP_FAIL);
    assert(esp_vision_storage_get_primary(&primary) == ESP_OK && primary == ESP_VISION_STORAGE_VOLUME_SD);
    nvs_read_error = ESP_FAIL;
    bridges = 0;
    assert(!esp_vision_storage_mount_micropython());
    assert(esp_vision_storage_get_primary(&primary) == ESP_FAIL && primary == ESP_VISION_STORAGE_VOLUME_COUNT);
    assert(active_primary == ESP_VISION_STORAGE_VOLUME_COUNT && bridges == 2);
    nvs_read_error = ESP_OK;
    stored_primary = 0xff;
    assert(esp_vision_storage_get_primary(&primary) == ESP_ERR_INVALID_STATE);
    assert(primary == ESP_VISION_STORAGE_VOLUME_COUNT);
    assert(esp_vision_storage_set_primary(ESP_VISION_STORAGE_VOLUME_COUNT) == ESP_ERR_INVALID_ARG);

    reset();
    flash_result = ESP_FAIL;
    esp_vision_storage_init();
    assert(esp_vision_storage_retry(ESP_VISION_STORAGE_VOLUME_SD) == ESP_OK);
    assert(esp_vision_storage_set_primary(ESP_VISION_STORAGE_VOLUME_SD) == ESP_OK);
    fail_root_mount = true;
    assert(!esp_vision_storage_mount_micropython());
    assert(active_primary == ESP_VISION_STORAGE_VOLUME_COUNT && bridges == 1);
    fail_root_mount = false;
    bridges = 0;
    assert(esp_vision_storage_mount_micropython());
    assert(active_primary == ESP_VISION_STORAGE_VOLUME_SD && bridges == 2);
}

int main(void)
{
    assert(ESP_VISION_STORAGE_FLASH_FORMAT_IF_NO_FILESYSTEM == EV_EXPECT_FLASH_FORMAT);
    assert(ESP_VISION_STORAGE_SD_FORMAT_IF_NO_FILESYSTEM == EV_EXPECT_SD_FORMAT);
    reset();
    assert(esp_vision_storage_init() == ESP_OK);
    assert(flash_calls == ESP_VISION_STORAGE_AUTO_MOUNT_FLASH);
    assert(sd_calls == 0); // Cold hardware setup must not probe the removable card.
    assert(flash_policy == (bool)(ESP_VISION_STORAGE_AUTO_MOUNT_FLASH && ESP_VISION_STORAGE_FLASH_FORMAT_IF_NO_FILESYSTEM));
    esp_vision_storage_mount_micropython();
    assert(sd_calls == ESP_VISION_STORAGE_AUTO_MOUNT_SD);
    assert(sd_policy == (bool)(ESP_VISION_STORAGE_AUTO_MOUNT_SD && ESP_VISION_STORAGE_SD_FORMAT_IF_NO_FILESYSTEM));
    assert(bridges == 2 * ESP_VISION_STORAGE_AUTO_MOUNT_FLASH + ESP_VISION_STORAGE_AUTO_MOUNT_SD);
    if (ESP_VISION_STORAGE_AUTO_MOUNT_FLASH) {
        assert(strcmp(mount_paths[0], "/") == 0 && strcmp(mount_paths[1], "/flash") == 0);
        assert(strcmp(base_paths[0], "/flash") == 0 && strcmp(base_paths[1], "/flash") == 0);
    } else {
        esp_vision_storage_status_t status;
        esp_vision_storage_get_status(ESP_VISION_STORAGE_VOLUME_FLASH, &status);
        assert(status.state == ESP_VISION_STORAGE_UNMOUNTED && status.present && !status.mounted);
        assert(status.address == partition.address && status.size == partition.size);
    }
    if (ESP_VISION_STORAGE_AUTO_MOUNT_SD) {
        assert(strcmp(mount_paths[bridges - 1], "/sdcard") == 0);
    }
    assert(esp_vision_storage_init() == ESP_OK);
    assert(flash_calls == ESP_VISION_STORAGE_AUTO_MOUNT_FLASH && sd_calls == ESP_VISION_STORAGE_AUTO_MOUNT_SD);
    if (!ESP_VISION_STORAGE_AUTO_MOUNT_SD) {
        esp_vision_storage_status_t status;
        esp_vision_storage_get_status(ESP_VISION_STORAGE_VOLUME_SD, &status);
        assert(status.state == ESP_VISION_STORAGE_UNMOUNTED && status.present && !status.mounted);
    }
    assert(esp_vision_storage_retry(ESP_VISION_STORAGE_VOLUME_FLASH) == ESP_OK);
    assert(esp_vision_storage_retry(ESP_VISION_STORAGE_VOLUME_SD) == ESP_OK);
    assert(flash_calls == 1 && sd_calls == 1);
    if (!ESP_VISION_STORAGE_AUTO_MOUNT_FLASH) {
        assert(!flash_policy);
    }
    if (!ESP_VISION_STORAGE_AUTO_MOUNT_SD) {
        assert(!sd_policy);
    }
    bridges = 0;
    esp_vision_storage_mount_micropython();
    assert(bridges == 3 && flash_calls == 1 && sd_calls == 1);

    reset();
    flash_result = ESP_FAIL;
    esp_vision_storage_init();
    assert(!s_flash_mounted && sd_calls == 0);
    bridges = 0;
    esp_vision_storage_mount_micropython();
    assert(sd_calls == ESP_VISION_STORAGE_AUTO_MOUNT_SD);
    assert(bridges == ESP_VISION_STORAGE_AUTO_MOUNT_SD);
    if (bridges) {
        assert(strcmp(mount_paths[0], "/sdcard") == 0);
    }

    reset();
    sd_result = ESP_FAIL;
    assert(esp_vision_storage_init() == ESP_OK);
    assert(s_flash_mounted == (bool)ESP_VISION_STORAGE_AUTO_MOUNT_FLASH && !s_sdcard_mounted);
    bridges = 0;
    esp_vision_storage_mount_micropython();
    assert(sd_calls == ESP_VISION_STORAGE_AUTO_MOUNT_SD); // No second cold-boot probe.
    bridges = 0;
    esp_vision_storage_mount_micropython();
    assert(sd_calls == 2 * ESP_VISION_STORAGE_AUTO_MOUNT_SD); // Soft-reset retry honors the board flag.

    reset();
    fail_allocation = 1;
    assert(esp_vision_storage_init() == ESP_ERR_NO_MEM);
    assert(flash_calls == 0 && sd_calls == 0);
    esp_vision_storage_mount_micropython();
    assert(sd_calls == ESP_VISION_STORAGE_AUTO_MOUNT_SD);
    reset();
    fail_allocation = 2;
    assert(esp_vision_storage_init() == ESP_OK);
    assert(flash_calls == ESP_VISION_STORAGE_AUTO_MOUNT_FLASH && sd_calls == 0);
    assert(esp_vision_storage_sdcard_try_mount() == ESP_ERR_NO_MEM);
    test_primary_selection();
    return 0;
}
