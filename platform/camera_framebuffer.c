/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "camera.h"

#include <limits.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "ev_memory.h"
#include "sdkconfig.h"

static TaskHandle_t s_camera_vm_task;
// JPEG DMA reads the snapshot at 16-byte alignment. IDF writes back the
// input span before DMA and allows cache-unaligned addresses and lengths.
static const size_t SNAPSHOT_ALIGNMENT = 16;
static uint8_t *s_snapshot;
static size_t s_snapshot_capacity;
static esp_vision_libs_image_view_t s_observed_frame;
static uint8_t *s_observed_pixels;
static size_t s_observed_capacity;
static esp_err_t s_observed_result = ESP_ERR_INVALID_STATE;

bool esp_vision_camera_is_vm_task(void)
{
    return (s_camera_vm_task != NULL) && (xTaskGetCurrentTaskHandle() == s_camera_vm_task);
}

#if defined(CONFIG_IDF_TARGET_ESP32S3)
static uint8_t *s_private_decode_target;

bool esp_vision_camera_is_private_decode_target(const void *pixels)
{
    return esp_vision_camera_is_vm_task() && pixels && pixels == s_private_decode_target;
}
#endif

void esp_vision_camera_invalidate_observed_frame(void)
{
    if (!esp_vision_camera_is_vm_task()) {
        return;
    }
    heap_caps_free(s_observed_pixels);
    memset(&s_observed_frame, 0, sizeof(s_observed_frame));
    s_observed_pixels = NULL;
    s_observed_capacity = 0;
    s_observed_result = ESP_ERR_INVALID_STATE;
}

void esp_vision_camera_release_snapshot_buffer(void)
{
    if (!esp_vision_camera_is_vm_task()) {
        return;
    }
    esp_vision_camera_invalidate_observed_frame();
    heap_caps_free(s_snapshot);
    s_snapshot = NULL;
    s_snapshot_capacity = 0;
}

void esp_vision_camera_framebuffer_init0(void)
{
    // Called by main.c before camera initialization, also after a VM soft reset.
    // Never let a Python worker task acquire camera state from the main task.
    if (s_camera_vm_task == NULL) {
        s_camera_vm_task = xTaskGetCurrentTaskHandle();
    }
    esp_vision_camera_release_snapshot_buffer();
}

esp_err_t esp_vision_camera_get_snapshot_buffer(size_t size, uint8_t **pixels)
{
    if ((pixels == NULL) || (size == 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    *pixels = NULL;
    if (!esp_vision_camera_is_vm_task()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_snapshot_capacity < size) {
        uint8_t *next = esp_vision_memory_aligned_alloc(SNAPSHOT_ALIGNMENT, size, MALLOC_CAP_8BIT);
        if (next == NULL) {
            return ESP_ERR_NO_MEM;
        }
        heap_caps_free(s_snapshot);
        s_snapshot = next;
        s_snapshot_capacity = size;
    }
    *pixels = s_snapshot;
    return ESP_OK;
}

static bool camera_frame_view(uint8_t *pixels, size_t pixels_size, esp_vision_libs_image_view_t *view)
{
    size_t size = esp_vision_camera_frame_size();
    uint32_t width = esp_vision_camera_get_width();
    uint32_t height = esp_vision_camera_get_height();
    esp_vision_libs_pixel_format_t format = esp_vision_camera_get_pixformat();
    size_t bpp = (format == ESP_VISION_LIBS_RGB565_LE) ? 2 : (format == ESP_VISION_LIBS_GRAY8) ? 1 : 0;
    if ((pixels == NULL) || (size == 0) || (size > pixels_size) || (size > UINT32_MAX) ||
            (width == 0) || (height == 0) || (width > INT32_MAX) || (height > INT32_MAX) ||
            (bpp == 0) || (width > (SIZE_MAX / height / bpp)) ||
            (size != (size_t)width * height * bpp)) {
        return false;
    }
    *view = (esp_vision_libs_image_view_t) {
        .data = pixels, .size_bytes = size, .width = width, .height = height,
        .stride_bytes = width * bpp, .format = format,
    };
    return true;
}

static uint8_t *camera_observed_storage(size_t size)
{
    if (s_observed_capacity >= size) {
        return s_observed_pixels;
    }
#if defined(CONFIG_IDF_TARGET_ESP32S3)
    return esp_vision_memory_aligned_alloc(SNAPSHOT_ALIGNMENT, size, MALLOC_CAP_8BIT);
#else
    return esp_vision_memory_malloc_preferred(size, MALLOC_CAP_8BIT, ESP_VISION_MEMORY_PREFER_SPIRAM);
#endif
}

static void camera_install_observed_storage(uint8_t *pixels, size_t size)
{
    if (pixels != s_observed_pixels) {
        heap_caps_free(s_observed_pixels);
        s_observed_pixels = pixels;
        s_observed_capacity = size;
    }
}

esp_err_t esp_vision_camera_capture(uint8_t *pixels, size_t pixels_size, esp_vision_libs_image_view_t *captured)
{
    if (!esp_vision_camera_is_vm_task()) {
        return ESP_ERR_INVALID_STATE;
    }
    // Do not let an earlier publication masquerade as a failed acquisition.
    if (s_observed_result != ESP_ERR_NO_MEM) {
        s_observed_result = ESP_ERR_INVALID_STATE;
    }
    esp_vision_libs_image_view_t view;
    bool observation_oom = false;
#if defined(CONFIG_IDF_TARGET_ESP32S3)
    if (s_observed_result != ESP_ERR_NO_MEM && esp_vision_camera_is_ready() &&
            camera_frame_view(pixels, pixels_size, &view)) {
        uint8_t *observer = camera_observed_storage(view.size_bytes);
        if (observer) {
            // An unsuccessful JPEG decode can write a prefix. Decode into the
            // private observer buffer, then publish and copy on success.
            s_private_decode_target = observer;
            esp_err_t ret = esp_vision_camera_capture_into(observer, view.size_bytes);
            s_private_decode_target = NULL;
            if (ret != ESP_OK) {
                if (observer != s_observed_pixels) {
                    heap_caps_free(observer);
                }
                return ret;
            }
            camera_install_observed_storage(observer, view.size_bytes);
            memcpy(pixels, observer, view.size_bytes);
            if (captured) {
                *captured = view;
            }
            view.data = s_observed_pixels;
            s_observed_frame = view;
            s_observed_result = ESP_OK;
            return ESP_OK;
        }
        observation_oom = true;
    }
#endif
    esp_err_t ret = esp_vision_camera_capture_into(pixels, pixels_size);
    if (ret != ESP_OK) {
        return ret;
    }
    if (!camera_frame_view(pixels, pixels_size, &view)) {
        // A malformed backend result cannot publish out-of-bounds memory.
        s_observed_result = ESP_ERR_INVALID_SIZE;
        return captured ? ESP_ERR_INVALID_SIZE : ESP_OK;
    }
    if (captured) {
        *captured = view;
    }
    if (s_observed_result == ESP_ERR_NO_MEM) {
        // Retry after reconfiguration/reset, not malloc on every camera frame.
        return ESP_OK;
    }
    uint8_t *observer = observation_oom ? NULL : camera_observed_storage(view.size_bytes);
    if (!observer) {
        s_observed_result = ESP_ERR_NO_MEM;
        return ESP_OK;
    }
    camera_install_observed_storage(observer, view.size_bytes);
    // Capture backends return only after DMA/PPA completion and cache sync.
    // This CPU-owned copy never borrows GC-managed user buffers or DMA buffers.
    memcpy(s_observed_pixels, view.data, view.size_bytes);
    view.data = s_observed_pixels;
    s_observed_frame = view;
    s_observed_result = ESP_OK;
    return ESP_OK;
}

esp_err_t esp_vision_camera_get_observed_frame(esp_vision_libs_image_view_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    if (!esp_vision_camera_is_vm_task() || !esp_vision_camera_is_ready()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_observed_result != ESP_OK) {
        return s_observed_result;
    }
    // The RPC dispatcher and camera mutators run on the same VM task. JPEG
    // encoding completes in that call; neither Python scheduling nor transport
    // cancellation can recycle the borrowed pixels before it finishes.
    *out = s_observed_frame;
    return ESP_OK;
}
