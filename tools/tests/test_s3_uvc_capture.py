# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise the S3 UVC capture loop with deterministic frame and wakeup timing."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tools.tests.test_ov2710_lifecycle import function

ROOT = Path(__file__).resolve().parents[2]

HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
typedef int esp_err_t;
typedef uint32_t TickType_t;
typedef struct {const void *data; size_t size_bytes;} esp_vision_libs_bytes_view_t;
typedef struct {void *data; size_t capacity_bytes, width, height, stride_bytes, format;} esp_vision_libs_image_buffer_t;
enum { ESP_OK, ESP_ERR_INVALID_STATE, ESP_ERR_INVALID_SIZE, ESP_ERR_NOT_FOUND,
       ESP_ERR_TIMEOUT, ESP_ERR_INVALID_RESPONSE, ESP_ERR_NO_MEM };
#define pdTRUE 1
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(ms) (ms)
#define ESP_VISION_CAMERA_UVC_FRAME_TIMEOUT_MS 6
#define esp_vision_camera_is_vm_task() true
#define esp_vision_camera_is_ready() (s_uvc.device_present)
#define esp_vision_camera_frame_size() 8
#define esp_vision_apply_flip_mirror(...) ((void)0)
static struct {int width, height, output_pixfmt;} s_camera = {2, 2, 1};
static uint8_t jpeg[] = {0, 255, 216, 'b', 0, 255, 217, 0};
static struct {
    int jpeg_lock, frame_sem;
    bool device_present;
    size_t jpeg_len;
    uint32_t jpeg_seq, consumed_seq;
    uint8_t *jpeg_buf;
} s_uvc = {0, 1, true, sizeof(jpeg), 1, 0, jpeg};
static const char *events;
static unsigned decodes;
static bool locked;
static TickType_t now;
static TickType_t xTaskGetTickCount(void) { return now; }
static int xSemaphoreTake(int sem, TickType_t ticks) {
    assert(!locked);
    if (sem == s_uvc.jpeg_lock) {
        locked = true;
        return pdTRUE;
    }
    assert(sem == s_uvc.frame_sem && ticks > 0 && ticks <= ESP_VISION_CAMERA_UVC_FRAME_TIMEOUT_MS);
    if (!*events) {
        now += ticks;
        return 0;
    }
    ++now;
    char event = *events++;
    if (event == 'd') s_uvc.device_present = false;
    else if (event != 's') {
        ++s_uvc.jpeg_seq;
        s_uvc.jpeg_len = event == 't' ? 5 : sizeof(jpeg);
        jpeg[3] = event;
    }
    return pdTRUE;
}
static void xSemaphoreGive(int sem) {
    assert(sem == s_uvc.jpeg_lock && locked);
    locked = false;
}
static int esp_vision_jpeg_decode(esp_vision_libs_bytes_view_t src, esp_vision_libs_image_buffer_t *dst) {
    assert(locked && src.data == jpeg + 1 && src.size_bytes == 6 && dst->capacity_bytes == 8);
    ++decodes;
    if (jpeg[3] == 'm') return ESP_ERR_NO_MEM;
    return jpeg[3] == 'g' ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}
'''

CASES = r'''
static void check(const char *script, int result, unsigned calls, unsigned elapsed) {
    uint8_t pixels[8];
    events = script;
    decodes = 0;
    s_uvc.device_present = true;
    TickType_t start = now = UINT32_MAX - 2;
    assert(esp_vision_camera_capture_into(pixels, sizeof(pixels)) == result);
    assert(!locked && decodes == calls && now - start == elapsed);
}
int main(void) {
    const uint8_t joined[] = {
        0xff, 0xd8, 1, 0xff, 0xd9, 0, 0xff, 0xd8, 2, 0xff, 0xd9, 0, 0xff, 0xd8
    };
    const uint8_t nested[] = {0xff, 0xd8, 0xff, 0xd8, 1, 0xff, 0xd9, 2, 0xff, 0xd9};
    const uint8_t *ptr;
    size_t len;
    assert(esp_vision_uvc_extract_jpeg_slice(joined, sizeof(joined), &ptr, &len));
    assert(ptr == joined + 6 && len == 5);
    assert(esp_vision_uvc_extract_jpeg_slice(nested, sizeof(nested), &ptr, &len));
    assert(ptr == nested && len == sizeof(nested));
    assert(!esp_vision_uvc_extract_jpeg_slice(joined, 4, &ptr, &len));
    // First notification refers to a prequeued bad frame. The second is stale.
    check("ssbg", ESP_OK, 3, 4);
    check("tg", ESP_OK, 1, 2);  // missing EOI never reaches the decoder
    check("bbbg", ESP_OK, 4, 4);
    check("bbbbbbg", ESP_ERR_INVALID_RESPONSE, 6, 6);
    check("b", ESP_ERR_INVALID_RESPONSE, 1, 6);
    check("ssssssg", ESP_ERR_TIMEOUT, 0, 6);
    check("", ESP_ERR_TIMEOUT, 0, 6);
    check("bd", ESP_ERR_NOT_FOUND, 1, 2);
    check("mg", ESP_ERR_NO_MEM, 1, 1);
    return 0;
}
'''


class S3UvcCaptureTests(unittest.TestCase):
    def test_frame_boundaries_and_retry_deadline(self):
        compiler = shutil.which('cc')
        if not compiler:
            self.skipTest('native C compiler unavailable')
        source = (ROOT / 'boards/ESP32_S3_DEVKITC_UVC/camera.c').read_text()
        code = '\n'.join((HARNESS, function(source, 'static bool esp_vision_uvc_extract_jpeg_slice('),
                          function(source, 'esp_err_t esp_vision_camera_capture_into('), CASES))
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / 'capture'
            subprocess.run([compiler, '-std=c11', '-Wall', '-Wextra', '-Werror', '-x', 'c', '-', '-o', binary],
                           input=code, text=True, check=True)
            subprocess.run([binary], check=True, timeout=10)
