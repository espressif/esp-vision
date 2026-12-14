/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <openssl/evp.h>
#include "ev_file_transfer.h"
#include "storage.h"

static ev_session_snapshot_t current;
static uint32_t clock_ms;
static unsigned int gate, closes, writes;
static bool deny_gate, fail_write, fail_sync, fail_close, fail_publish;
static size_t partial_write;
static const char *root;
static bool flash_mounted = true;
static bool sd_mounted = true;
static esp_vision_storage_volume_t root_volume = ESP_VISION_STORAGE_VOLUME_FLASH;
static esp_vision_storage_volume_t gate_volume;

esp_vision_storage_volume_t esp_vision_storage_root_volume(void)
{
    return root_volume;
}

bool esp_vision_storage_flash_is_mounted(void)
{
    return flash_mounted;
}
bool esp_vision_storage_sdcard_is_mounted(void)
{
    return sd_mounted;
}

bool ev_session_snapshot(ev_session_snapshot_t *out)
{
    *out = current;
    return true;
}
int64_t esp_timer_get_time(void)
{
    return (int64_t)clock_ms * 1000;
}

bool esp_vision_msc_writer_vfs_begin(esp_vision_storage_volume_t volume, bool writing)
{
    assert(writing);
    if (deny_gate) {
        return false;
    }
    assert(gate == 0 && volume < ESP_VISION_STORAGE_VOLUME_COUNT);
    gate_volume = volume;
    ++gate;
    return true;
}
bool esp_vision_msc_writer_vfs_finish(esp_vision_storage_volume_t volume)
{
    assert(volume == gate_volume && gate == 1);
    --gate;
    return true;
}
ssize_t ev_test_write(int fd, const void *buffer, size_t size)
{
    assert(gate == 1);
    ++writes;
    if (fail_write) {
        errno = ENOSPC;
        return -1;
    } if (partial_write && size > partial_write) {
        size = partial_write;
    } return write(fd, buffer, size);
}
int ev_test_close(int fd)
{
    ++closes;
    if (fail_close) {
        errno = EIO;
        return -1;
    } return close(fd);
}
int ev_test_fsync(int fd)
{
    if (fail_sync) {
        errno = EIO;
        return -1;
    } return fsync(fd);
}
int ev_test_rename(const char *src, const char *dst)
{
    struct stat st;
    if (stat(dst, &st) == 0) {
        errno = EEXIST;    /* FatFS, unlike POSIX. */
        return -1;
    }
    if (fail_publish && strstr(src, ".tmp") && !strstr(src, ".old") && !strstr(dst, ".old")) {
        errno = EIO;
        return -1;
    }
    return rename(src, dst);
}

static void digest(const uint8_t *data, size_t size, char output[65])
{
    unsigned char hash[32]; unsigned int length;
    EVP_MD_CTX *context = EVP_MD_CTX_new(); assert(context);
    assert(EVP_DigestInit_ex(context, EVP_sha256(), NULL));
    assert(EVP_DigestUpdate(context, data, size)); assert(EVP_DigestFinal_ex(context, hash, &length));
    EVP_MD_CTX_free(context); assert(length == 32);
    for (size_t i = 0; i < 32; ++i) {
        snprintf(output + i * 2, 3, "%02x", hash[i]);
    }
}
static void physical(char *output, const char *path)
{
    assert(snprintf(output, 512, "%s%s", root, path) < 512);
}
static void seed_old(void)
{
    char path[512];
    physical(path, "/target");
    FILE *file = fopen(path, "wb");
    assert(file);
    assert(fwrite("OLD", 1, 3, file) == 3);
    assert(fclose(file) == 0);
}
static void assert_old(void)
{
    char path[512], bytes[8] = {0};
    physical(path, "/target");
    FILE *file = fopen(path, "rb");
    assert(file);
    assert(fread(bytes, 1, 8, file) == 3);
    assert(strcmp(bytes, "OLD") == 0);
    fclose(file);
}
static void packet(uint8_t *out, const char *id, uint32_t offset, const uint8_t *data, size_t size)
{
    for (size_t i = 0; i < 16; ++i) {
        unsigned int value;
        assert(sscanf(id + i * 2, "%2x", &value) == 1);
        out[i] = (uint8_t)value;
    }
    for (size_t i = 0; i < 4; ++i) {
        out[16 + i] = (uint8_t)(offset >> (8 * i));
    }
    memcpy(out + 20, data, size);
}
static void begin(char id[33], const uint8_t *data, size_t size)
{
    static unsigned int sequence;
    ++sequence;
    for (size_t i = 0; i < 16; ++i) {
        snprintf(id + i * 2, 3, "%02x", (sequence + (unsigned int)i) & 255);
    }
    char hash[65]; digest(data, size, hash);
    assert(ev_file_transfer_begin(&current, "/target", true, (uint32_t)size, hash, id) == NULL);
    assert(gate == 1);
}
static void assert_error(const char *actual, const char *expected)
{
    assert(actual);
    if (strcmp(actual, expected)) {
        fprintf(stderr, "expected %s got %s\n", expected, actual);
        abort();
    }
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    root = argv[1];
    current.has_owner = current.vm_ready = current.handshake_complete = true;
    current.owner_link.transport_id = EV_TRANSPORT_USJ; current.owner_link.generation = 1;
    current.vm_epoch = current.transition_id = current.input_generation = 1;
    strcpy(current.session_id, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    assert(ev_file_transfer_init());
    uint8_t *data = malloc(2 * 1024 * 1024); assert(data);
    for (size_t i = 0; i < 2 * 1024 * 1024; ++i) {
        data[i] = (uint8_t)(i * 73 + i / 256 * 17);
    }
    uint8_t frame[EV_FILE_PAYLOAD_MAX]; char id[33], other[33], hash[65]; uint32_t received;
    seed_old();
    begin(id, data, 2 * 1024 * 1024);
    for (uint32_t offset = 0; offset < 2 * 1024 * 1024; offset += EV_FILE_CHUNK_BYTES) {
        packet(frame, id, offset, data + offset, EV_FILE_CHUNK_BYTES);
        assert(ev_file_transfer_write(&current, frame, sizeof(frame), &received) == NULL);
        assert(received == offset + EV_FILE_CHUNK_BYTES); assert(gate == 1 && closes == 0);
    }
    assert(ev_file_transfer_end(&current, id, true, &received) == NULL);
    assert(received == 2 * 1024 * 1024 && gate == 0 && closes == 1 && writes == 128);
    char path[512]; physical(path, "/target"); FILE *file = fopen(path, "rb"); assert(file);
    for (size_t i = 0; i < 2 * 1024 * 1024; ++i) {
        assert(fgetc(file) == data[i]);
    }
    assert(fgetc(file) == EOF); fclose(file);
    seed_old(); digest(data, 4096, hash);
    assert_error(ev_file_transfer_begin(&current, "/target", false, 4096, hash, id), "FILE_EXISTS"); assert(gate == 0); assert_old();
    begin(id, data, 4096);
    assert_error(ev_file_transfer_begin(&current, "/other", true, 4096, hash, other), "TRANSFER_BUSY");
    packet(frame, id, 1, data, 4096); assert_error(ev_file_transfer_write(&current, frame, 4116, &received), "INVALID_OFFSET_OR_SIZE");
    packet(frame, id, 0, data, 12); assert_error(ev_file_transfer_write(&current, frame, 32, &received), "INVALID_OFFSET_OR_SIZE");
    assert_error(ev_file_transfer_end(&current, id, true, &received), "FILE_INCOMPLETE");
    packet(frame, id, 0, data, 4096); assert(ev_file_transfer_write(&current, frame, 4116, &received) == NULL);
    assert_error(ev_file_transfer_write(&current, frame, 4116, &received), "INVALID_OFFSET_OR_SIZE");
    assert(ev_file_transfer_end(&current, id, false, &received) == NULL); assert(gate == 0); assert_old();
    memset(hash, '0', 64); hash[64] = 0;
    assert(ev_file_transfer_begin(&current, "/target", true, 4096, hash, id) == NULL);
    packet(frame, id, 0, data, 4096); assert(ev_file_transfer_write(&current, frame, 4116, &received) == NULL);
    assert_error(ev_file_transfer_end(&current, id, true, &received), "HASH_MISMATCH"); assert(gate == 0); assert_old();
    begin(id, data, 4096); fail_write = true;
    packet(frame, id, 0, data, 4096); assert_error(ev_file_transfer_write(&current, frame, 4116, &received), "FILE_WRITE_FAILED"); fail_write = false; assert(gate == 0); assert_old();
    begin(id, data, 4096); partial_write = 123;
    packet(frame, id, 0, data, 4096); assert(ev_file_transfer_write(&current, frame, 4116, &received) == NULL); partial_write = 0;
    fail_sync = true; assert_error(ev_file_transfer_end(&current, id, true, &received), "FILE_SYNC_FAILED"); fail_sync = false; assert(gate == 0); assert_old();
    begin(id, data, 4096); packet(frame, id, 0, data, 4096); assert(ev_file_transfer_write(&current, frame, 4116, &received) == NULL);
    fail_publish = true; assert_error(ev_file_transfer_end(&current, id, true, &received), "FILE_RENAME_FAILED"); fail_publish = false; assert(gate == 0); assert_old();
    begin(id, data, 4096); ++current.vm_epoch; ev_file_transfer_poll(); assert(gate == 0); assert_old();
    begin(id, data, 4096); clock_ms += 30001; ev_file_transfer_poll(); assert(gate == 0); assert_old();
    begin(id, data, 0); assert(ev_file_transfer_end(&current, id, true, &received) == NULL); assert(received == 0 && gate == 0);
    flash_mounted = false;
    digest(data, 4096, hash);
    assert_error(ev_file_transfer_begin(&current, "/target", true, 4096, hash, id), "STORAGE_UNAVAILABLE");
    assert(gate == 0);
    flash_mounted = true;
    sd_mounted = false;
    assert_error(ev_file_transfer_begin(&current, "/sdcard/target", true, 4096, hash, id), "STORAGE_UNAVAILABLE");
    assert(gate == 0);
    sd_mounted = true;
    deny_gate = true; digest(data, 4096, hash); assert_error(ev_file_transfer_begin(&current, "/target", true, 4096, hash, id), "STORAGE_READ_ONLY"); deny_gate = false;
    assert_error(ev_file_transfer_begin(&current, "/../bad", true, 4096, hash, id), "INVALID_ARGUMENT");
    assert_error(ev_file_transfer_begin(&current, "/flash", true, 4096, hash, id), "INVALID_ARGUMENT");
    seed_old();
    assert_error(ev_file_transfer_begin(&current, "/flash/target", false, 4096, hash, id), "FILE_EXISTS");
    assert(ev_file_transfer_begin(&current, "/flash/target", true, 4096, hash, id) == NULL);
    packet(frame, id, 0, data, 4096);
    assert(ev_file_transfer_write(&current, frame, 4116, &received) == NULL);
    assert(ev_file_transfer_end(&current, id, true, &received) == NULL);
    physical(path, "/target");
    file = fopen(path, "rb");
    assert(file);
    for (size_t i = 0; i < 4096; ++i) {
        assert(fgetc(file) == data[i]);
    }
    assert(fgetc(file) == EOF);
    fclose(file);
    // A partial prefix is an ordinary file, not the alias root.
    assert(ev_file_transfer_begin(&current, "/flash-not-alias", true, 0,
                                  "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", id) == NULL);
    assert(ev_file_transfer_end(&current, id, true, &received) == NULL);
    physical(path, "/flash-not-alias");
    assert(access(path, F_OK) == 0);
    digest(data, 0, hash);
    assert(ev_file_transfer_begin(&current, "/sdcard/sd-explicit", true, 0, hash, id) == NULL);
    assert(gate_volume == ESP_VISION_STORAGE_VOLUME_SD);
    assert(ev_file_transfer_end(&current, id, true, &received) == NULL);
    assert(snprintf(path, sizeof(path), "%s/sd-explicit", argv[2]) < (int)sizeof(path));
    assert(access(path, F_OK) == 0);
    physical(path, "/sd-explicit");
    assert(access(path, F_OK) == -1 && errno == ENOENT);

    root_volume = ESP_VISION_STORAGE_VOLUME_SD;
    assert_error(ev_file_transfer_begin(&current, "/./flash", true, 0, hash, id), "INVALID_ARGUMENT");
    assert(ev_file_transfer_begin(&current, "/./primary-only", true, 0, hash, id) == NULL);
    assert(gate_volume == ESP_VISION_STORAGE_VOLUME_SD);
    assert(ev_file_transfer_end(&current, id, true, &received) == NULL);
    assert(snprintf(path, sizeof(path), "%s/primary-only", argv[2]) < (int)sizeof(path));
    assert(access(path, F_OK) == 0);
    physical(path, "/primary-only");
    assert(access(path, F_OK) == -1 && errno == ENOENT);

    assert(ev_file_transfer_begin(&current, "/./flash/explicit", true, 0, hash, id) == NULL);
    assert(gate_volume == ESP_VISION_STORAGE_VOLUME_FLASH);
    assert(ev_file_transfer_end(&current, id, true, &received) == NULL);
    physical(path, "/explicit");
    assert(access(path, F_OK) == 0);
    flash_mounted = false;
    assert_error(ev_file_transfer_begin(&current, "/flash/unavailable", true, 0, hash, id), "STORAGE_UNAVAILABLE");
    flash_mounted = true;

    root_volume = ESP_VISION_STORAGE_VOLUME_COUNT;
    assert_error(ev_file_transfer_begin(&current, "/unavailable", true, 0, hash, id), "STORAGE_UNAVAILABLE");
    assert(ev_file_transfer_begin(&current, "/flash/explicit", true, 0, hash, id) == NULL);
    assert(gate_volume == ESP_VISION_STORAGE_VOLUME_FLASH);
    assert(ev_file_transfer_end(&current, id, true, &received) == NULL);
    root_volume = ESP_VISION_STORAGE_VOLUME_FLASH;

    begin(id, data, 4096); fail_close = true; assert_error(ev_file_transfer_end(&current, id, false, &received), "FILE_CLOSE_FAILED"); assert(gate == 1);
    assert_error(ev_file_transfer_begin(&current, "/other", true, 4096, hash, other), "TRANSFER_BUSY");
    free(data); puts("binary file engine: integrity, offsets, partial IO, FAT replacement/rollback, lifecycle and close barrier passed");
}
