# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise the production PPA dispatchers with a blocking driver stub."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
LIBS = ROOT / 'components/esp_vision_libs'
BACKEND = LIBS / 'src/backends/ppa'

IDF_HEADERS = r'''
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
typedef int ppa_operation_t;
typedef void *TaskHandle_t;
#define ESP_OK 0
#define MALLOC_CAP_SPIRAM 1U
#define MALLOC_CAP_DMA 2U
#define ESP_CACHE_MSYNC_FLAG_DIR_M2C 4U
enum {
    PPA_OPERATION_FILL = 1,
    PPA_FILL_COLOR_MODE_GRAY8,
    PPA_FILL_COLOR_MODE_RGB565,
    PPA_TRANS_MODE_BLOCKING,
    PPA_OPERATION_SRM,
    PPA_OPERATION_BLEND,
    PPA_SRM_COLOR_MODE_GRAY8,
    PPA_SRM_COLOR_MODE_RGB565,
    PPA_BLEND_COLOR_MODE_RGB565,
};
typedef enum {
    PPA_SRM_ROTATION_ANGLE_0, PPA_SRM_ROTATION_ANGLE_90,
    PPA_SRM_ROTATION_ANGLE_180, PPA_SRM_ROTATION_ANGLE_270,
} ppa_srm_rotation_angle_t;
typedef int ppa_srm_color_mode_t;
typedef struct mock_ppa_client *ppa_client_handle_t;
typedef struct {
    int oper_type;
    unsigned max_pending_trans_num;
} ppa_client_config_t;
typedef union {
    struct { uint32_t b : 8, g : 8, r : 8, a : 8; };
    uint32_t val;
} color_pixel_argb8888_data_t;
typedef union {
    uint8_t gray;
    uint8_t val;
} color_pixel_gray8_data_t;
typedef struct {
    struct {
        void *buffer;
        unsigned buffer_size, pic_w, pic_h, block_offset_x, block_offset_y;
        int fill_cm;
    } out;
    unsigned fill_block_w, fill_block_h;
    union {
        color_pixel_argb8888_data_t fill_argb_color;
        color_pixel_gray8_data_t fill_gray8_color;
        uint32_t fill_color_val;
    };
    int mode;
} ppa_fill_oper_config_t;
typedef struct {
    const void *buffer;
    unsigned pic_w, pic_h, block_w, block_h, block_offset_x, block_offset_y;
    int srm_cm, blend_cm;
} ppa_in_pic_blk_config_t;
typedef struct {
    void *buffer;
    unsigned buffer_size, pic_w, pic_h, block_offset_x, block_offset_y;
    int srm_cm, blend_cm;
} ppa_out_pic_blk_config_t;
typedef struct {
    ppa_in_pic_blk_config_t in;
    ppa_out_pic_blk_config_t out;
    float scale_x, scale_y;
    ppa_srm_rotation_angle_t rotation_angle;
    bool mirror_x, mirror_y;
    int mode;
} ppa_srm_oper_config_t;
typedef struct {
    ppa_in_pic_blk_config_t in_bg, in_fg;
    ppa_out_pic_blk_config_t out;
    int mode;
} ppa_blend_oper_config_t;
bool efuse_hal_flash_encryption_enabled(void);
esp_err_t ppa_do_scale_rotate_mirror(ppa_client_handle_t client, const ppa_srm_oper_config_t *config);
esp_err_t ppa_do_blend(ppa_client_handle_t client, const ppa_blend_oper_config_t *config);
bool xPortInIsrContext(void);
bool xPortCanYield(void);
void vTaskDelay(unsigned ticks);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
bool esp_ptr_dma_ext_capable(const void *buffer);
esp_err_t esp_cache_get_alignment(unsigned caps, size_t *alignment);
esp_err_t esp_cache_msync(void *data, size_t bytes, unsigned flags);
esp_err_t ppa_register_client(const ppa_client_config_t *config, ppa_client_handle_t *client);
esp_err_t ppa_unregister_client(ppa_client_handle_t client);
esp_err_t ppa_do_fill(ppa_client_handle_t client, const ppa_fill_oper_config_t *config);
'''

FIXTURE = r'''
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <string.h>

#include "ppa_idf_mock.h"
#include "evl_ppa.h"

#if CONFIG_IDF_TARGET_ESP32P4
enum { WIDTH = 800, HEIGHT = 640, ALIGN = 128 };
#else
enum { WIDTH = 320, HEIGHT = 240, ALIGN = 64 };
#endif
_Alignas(ALIGN) static uint8_t storage[2 * WIDTH * HEIGHT + ALIGN];
enum { SOURCE_W = WIDTH + 32, SOURCE_H = HEIGHT + 32 };
_Alignas(ALIGN) static uint8_t source_pixels[2 * SOURCE_W * SOURCE_H];
static struct mock_ppa_client { bool live; int operation; } driver;
static unsigned registrations, unregistrations, fills, srms, blends, syncs, accounting;
static const esp_vision_libs_context_t context = (esp_vision_libs_context_t) &driver;
static bool fail_register, fail_submit, encrypted;
static atomic_bool hold_dma, entered_dma, camera_waiting;

void evl_context_accounting_incomplete(esp_vision_libs_context_t owner)
{
    assert(owner == context);
    accounting++;
}

bool xPortInIsrContext(void)
{
    return false;
}

bool xPortCanYield(void)
{
    return true;
}

TaskHandle_t xTaskGetCurrentTaskHandle(void)
{
    static _Thread_local int task;
    return &task;
}

void vTaskDelay(unsigned ticks)
{
    assert(ticks == 1);
    atomic_store(&camera_waiting, true);
    sched_yield();
}

bool efuse_hal_flash_encryption_enabled(void)
{
    return encrypted;
}

bool esp_ptr_dma_ext_capable(const void *buffer)
{
    const uintptr_t addr = (uintptr_t)buffer;
    return (addr >= (uintptr_t)storage && addr - (uintptr_t)storage < sizeof(storage)) ||
           (addr >= (uintptr_t)source_pixels && addr - (uintptr_t)source_pixels < sizeof(source_pixels));
}

esp_err_t esp_cache_get_alignment(unsigned caps, size_t *alignment)
{
    assert(caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA));
    *alignment = ALIGN;
    return ESP_OK;
}

esp_err_t esp_cache_msync(void *data, size_t bytes, unsigned flags)
{
    assert((uintptr_t)data % ALIGN == 0 && bytes % ALIGN == 0);
    assert(flags == ESP_CACHE_MSYNC_FLAG_DIR_M2C && syncs < fills + srms + blends);
    syncs++;
    return ESP_OK;
}

esp_err_t ppa_register_client(const ppa_client_config_t *config, ppa_client_handle_t *client)
{
    assert(config->max_pending_trans_num == 1);
    assert(!driver.live);
    if (fail_register) {
        return 1;
    }
    driver.live = true;
    driver.operation = config->oper_type;
    *client = &driver;
    registrations++;
    return ESP_OK;
}

esp_err_t ppa_unregister_client(ppa_client_handle_t client)
{
    assert(client == &driver && driver.live && syncs == fills + srms + blends);
    driver.live = false;
    unregistrations++;
    return ESP_OK;
}

esp_err_t ppa_do_fill(ppa_client_handle_t client, const ppa_fill_oper_config_t *config)
{
    assert(client == &driver && driver.live && driver.operation == PPA_OPERATION_FILL);
    assert(config->mode == PPA_TRANS_MODE_BLOCKING);
    if (fail_submit) {
        return 1;
    }
    const size_t step = config->out.fill_cm == PPA_FILL_COLOR_MODE_RGB565 ? 2 : 1;
    /* Match the IDF driver's typed input contract and hardware output packer. */
    const uint16_t pixel = step == 2 ?
                           ((config->fill_argb_color.r >> 3) << 11) |
                           ((config->fill_argb_color.g >> 2) << 5) |
                           (config->fill_argb_color.b >> 3) :
                           config->fill_gray8_color.gray;
    assert(config->out.buffer_size == config->out.pic_w * config->out.pic_h * step);
    fills++;
    atomic_store(&entered_dma, true);
    while (atomic_load(&hold_dma)) {
        sched_yield();
    }
    uint8_t *data = config->out.buffer;
    for (unsigned y = config->out.block_offset_y; y < config->out.block_offset_y + config->fill_block_h; ++y) {
        for (unsigned x = config->out.block_offset_x; x < config->out.block_offset_x + config->fill_block_w; ++x) {
            size_t offset = (y * config->out.pic_w + x) * step;
            data[offset] = pixel;
            if (step == 2) {
                data[offset + 1] = pixel >> 8;
            }
        }
    }
    return ESP_OK;
}

esp_err_t ppa_do_scale_rotate_mirror(ppa_client_handle_t client, const ppa_srm_oper_config_t *cfg)
{
    assert(client == &driver && driver.live && driver.operation == PPA_OPERATION_SRM);
    assert(cfg->mode == PPA_TRANS_MODE_BLOCKING && cfg->scale_x == 1 && cfg->scale_y == 1);
    assert(cfg->out.buffer_size == cfg->in.block_w * cfg->in.block_h *
           (cfg->in.srm_cm == PPA_SRM_COLOR_MODE_RGB565 ? 2 : 1));
    assert(cfg->in.srm_cm == cfg->out.srm_cm);
    const unsigned step = cfg->in.srm_cm == PPA_SRM_COLOR_MODE_RGB565 ? 2 : 1;
    const unsigned w = cfg->in.block_w, h = cfg->in.block_h;
    const unsigned dw = cfg->out.pic_w, dh = cfg->out.pic_h;
    const uint8_t *in = cfg->in.buffer;
    uint8_t *out = cfg->out.buffer;
    for (unsigned row = 0; row < dh; row++) {
        const unsigned y = cfg->mirror_y ? dh - 1 - row : row;
        for (unsigned col = 0; col < dw; col++) {
            const unsigned x = cfg->mirror_x ? dw - 1 - col : col;
            unsigned sx = x, sy = y;
            switch (cfg->rotation_angle) {
            case PPA_SRM_ROTATION_ANGLE_90: sx = w - 1 - y; sy = x; break;
            case PPA_SRM_ROTATION_ANGLE_180: sx = w - 1 - x; sy = h - 1 - y; break;
            case PPA_SRM_ROTATION_ANGLE_270: sx = y; sy = h - 1 - x; break;
            default: break;
            }
            const size_t from = ((sy + cfg->in.block_offset_y) * cfg->in.pic_w + sx + cfg->in.block_offset_x) * step;
            memcpy(out + (row * dw + col) * step, in + from, step);
        }
    }
    srms++;
    return ESP_OK;
}

esp_err_t ppa_do_blend(ppa_client_handle_t client, const ppa_blend_oper_config_t *cfg)
{
    assert(client == &driver && driver.live && driver.operation == PPA_OPERATION_BLEND);
    assert(cfg->mode == PPA_TRANS_MODE_BLOCKING && cfg->in_bg.buffer == cfg->out.buffer);
    assert(cfg->in_fg.blend_cm == PPA_BLEND_COLOR_MODE_RGB565 && cfg->in_fg.blend_cm == cfg->out.blend_cm);
    assert(cfg->in_fg.block_w == cfg->in_bg.block_w && cfg->in_fg.block_h == cfg->in_bg.block_h);
    assert(cfg->in_bg.block_offset_x == cfg->out.block_offset_x && cfg->in_bg.block_offset_y == cfg->out.block_offset_y);
    for (unsigned y = 0; y < cfg->in_fg.block_h; y++) {
        const uint8_t *fg = cfg->in_fg.buffer;
        uint8_t *out = cfg->out.buffer;
        const size_t from = ((y + cfg->in_fg.block_offset_y) * cfg->in_fg.pic_w + cfg->in_fg.block_offset_x) * 2;
        const size_t to = ((y + cfg->out.block_offset_y) * cfg->out.pic_w + cfg->out.block_offset_x) * 2;
        memcpy(out + to, fg + from, cfg->in_fg.block_w * 2);
    }
    blends++;
    return ESP_OK;
}

static void geometry_and_blend(void)
{
    for (size_t i = 0; i < sizeof(source_pixels); i++) {
        source_pixels[i] = ((i * 131 + (i / 29) * 7) ^ (i >> 8));
    }
    const esp_vision_libs_rect_t roi = {16, 16, WIDTH, HEIGHT};
    for (unsigned step = 1; step <= 2; step++) {
        const esp_vision_libs_pixel_format_t format = step == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE;
        const esp_vision_libs_image_view_t source = {
            source_pixels, SOURCE_W * SOURCE_H * step, SOURCE_W, SOURCE_H, SOURCE_W * step, format
        };
        for (unsigned flags = 0; flags < 8; flags++) {
            const bool transpose = flags & 4, mx = flags & 1, my = flags & 2;
            const unsigned dw = transpose ? HEIGHT : WIDTH, dh = transpose ? WIDTH : HEIGHT;
            esp_vision_libs_image_buffer_t out = {storage, dw * dh * step, dw, dh, dw * step, format};
            const esp_vision_libs_transform_config_t orientation = {.transpose = transpose, .mirror_x = mx, .mirror_y = my};
            memset(storage, 0xa5, sizeof(storage));
            assert(evl_ppa_try_srm(NULL, &source, &roi, &orientation, &out) == ESP_VISION_LIBS_OK);
            for (unsigned y = 0; y < dh; y++) {
                for (unsigned x = 0; x < dw; x++) {
                    const unsigned rx = transpose ? y : x, ry = transpose ? x : y;
                    const unsigned sx = roi.x + (mx ? WIDTH - 1 - rx : rx);
                    const unsigned sy = roi.y + (my ? HEIGHT - 1 - ry : ry);
                    assert(!memcmp(storage + (y * dw + x) * step, source_pixels + (sy * SOURCE_W + sx) * step, step));
                }
            }
            assert(storage[dw * dh * step] == 0xa5);
        }
    }
    assert(srms == 16);
    const esp_vision_libs_image_view_t rgb = {
        source_pixels, sizeof(source_pixels), SOURCE_W, SOURCE_H, SOURCE_W * 2, ESP_VISION_LIBS_RGB565_LE
    };
    esp_vision_libs_image_buffer_t canvas = {storage, WIDTH * HEIGHT * 2, WIDTH, HEIGHT, WIDTH * 2, ESP_VISION_LIBS_RGB565_LE};
    encrypted = true;
    assert(evl_ppa_try_srm(NULL, &rgb, &roi, NULL, &canvas) == ESP_VISION_LIBS_UNSUPPORTED);
    encrypted = false;

    memset(storage, 0xa5, sizeof(storage));
    assert(evl_ppa_try_blend(NULL, &rgb, &canvas, 16, 16, 16, 8, 288, 224) == ESP_VISION_LIBS_OK);
    for (unsigned y = 0; y < HEIGHT; y++) {
        for (unsigned x = 0; x < WIDTH; x++) {
            const uint8_t *at = storage + 2 * (y * WIDTH + x);
            if (x >= 16 && x < 304 && y >= 8 && y < 232) {
                assert(!memcmp(at, source_pixels + ((y + 8) * SOURCE_W + x) * 2, 2));
            } else {
                assert(at[0] == 0xa5 && at[1] == 0xa5);
            }
        }
    }
    assert(blends == 1 && storage[WIDTH * HEIGHT * 2] == 0xa5);
    assert(evl_ppa_try_blend(NULL, &rgb, &canvas, 17, 16, 16, 8, 288, 224) == ESP_VISION_LIBS_UNSUPPORTED);
    evl_ppa_camera_reserve();
    assert(evl_ppa_try_srm(NULL, &rgb, &roi, NULL, &canvas) == ESP_VISION_LIBS_UNSUPPORTED);
    assert(evl_ppa_try_blend(NULL, &rgb, &canvas, 16, 16, 16, 8, 288, 224) == ESP_VISION_LIBS_UNSUPPORTED);
    evl_ppa_camera_release(true);
}

static void *fill_in_worker(void *image)
{
    assert(evl_ppa_try_fill(context, image, NULL, 73) == ESP_VISION_LIBS_OK);
    return NULL;
}

static void *start_camera(void *unused)
{
    (void)unused;
    evl_ppa_camera_reserve();
    return NULL;
}

int main(void)
{
#if CONFIG_IDF_TARGET_ESP32P4
    esp_vision_libs_image_buffer_t g = {storage, WIDTH * HEIGHT, WIDTH, HEIGHT, WIDTH, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t r = {storage, 2 * WIDTH * HEIGHT, WIDTH, HEIGHT, WIDTH * 2, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_image_view_t src = {source_pixels, r.capacity_bytes, WIDTH, HEIGHT, WIDTH * 2, r.format};
    const esp_vision_libs_rect_t small_fill = {0, 0, 320, 240};
    const esp_vision_libs_rect_t odd = {1, 0, WIDTH - 2, HEIGHT};
    const esp_vision_libs_rect_t window = {2, 3, WIDTH - 4, HEIGHT - 5};
    assert(evl_ppa_try_fill(context, &r, &small_fill, 7) == ESP_VISION_LIBS_UNSUPPORTED);
    assert(evl_ppa_try_fill(context, &g, &odd, 7) == ESP_VISION_LIBS_UNSUPPORTED);
    assert(evl_ppa_try_blend(context, &src, &r, 0, 0, 0, 0, 320, 240) == ESP_VISION_LIBS_UNSUPPORTED);
    esp_vision_libs_image_buffer_t qvga = {storage, 320 * 240 * 2, 320, 240, 640, r.format};
    assert(evl_ppa_try_blend(context, &src, &qvga, 0, 0, 0, 0, 320, 240) == ESP_VISION_LIBS_UNSUPPORTED);
    assert(!registrations);
    const esp_vision_libs_rect_t below = {0, 0, 638, 512};
    const esp_vision_libs_rect_t threshold = {0, 0, 640, 512};
    assert(evl_ppa_try_fill(context, &g, &below, 7) == ESP_VISION_LIBS_UNSUPPORTED);
    assert(evl_ppa_try_fill(context, &g, &threshold, 7) == ESP_VISION_LIBS_OK);
    memset(storage, 0x5a, sizeof(storage));
    for (unsigned color = 0; color < 256; ++color) {
        assert(evl_ppa_try_fill(context, &g, &window, color) == ESP_VISION_LIBS_OK);
        assert(storage[3 * WIDTH + 1] == 0x5a && storage[4 * WIDTH - 2] == 0x5a);
        assert(storage[3 * WIDTH + 2] == color && storage[3 * WIDTH + 3] == color);
        assert(storage[(HEIGHT - 2) * WIDTH - 3] == color && storage[(HEIGHT - 2) * WIDTH] == 0x5a);
    }
    memset(source_pixels, 0x36, sizeof(source_pixels));
    assert(evl_ppa_try_blend(context, &src, &r, 0, 0, 0, 0, WIDTH, HEIGHT) == ESP_VISION_LIBS_OK);
    assert(srms == 1 && !blends && !memcmp(storage, source_pixels, r.capacity_bytes));
    memset(storage, 0x5a, sizeof(storage));
    assert(evl_ppa_try_blend(context, &src, &r, 0, 0, 8, 1, WIDTH - 16, HEIGHT - 2) == ESP_VISION_LIBS_OK);
    assert(srms == 1 && blends == 1 && storage[WIDTH * 2 + 15] == 0x5a && storage[WIDTH * 2 + 16] == 0x36);
    assert(evl_ppa_try_blend(context, &src, &r, 8, 4, 16, 3, 448, 472) == ESP_VISION_LIBS_OK);
    assert(blends == 2);
    const esp_vision_libs_transform_config_t flip = {.mirror_y = true};
#if CONFIG_SPIRAM_SPEED == 250
    assert(evl_ppa_try_srm(context, &src, &small_fill, &flip, &qvga) == ESP_VISION_LIBS_OK);
    assert(srms == 2);
#else
    assert(evl_ppa_try_srm(context, &src, &small_fill, &flip, &qvga) == ESP_VISION_LIBS_UNSUPPORTED);
    assert(srms == 1);
#endif
    assert(syncs == fills + blends + srms);
    return 0;
#endif
    esp_vision_libs_image_buffer_t gray = {
        .data = storage, .capacity_bytes = WIDTH * HEIGHT, .width = WIDTH, .height = HEIGHT,
        .stride_bytes = WIDTH, .format = ESP_VISION_LIBS_GRAY8,
    };
    esp_vision_libs_image_buffer_t rgb = gray;
    rgb.capacity_bytes *= 2;
    rgb.stride_bytes *= 2;
    rgb.format = ESP_VISION_LIBS_RGB565_LE;

    const esp_vision_libs_rect_t small = {0, 0, 16, 16};
    memset(storage, 0xa5, sizeof(storage));
    assert(evl_ppa_try_fill(context, &gray, &small, 0) == ESP_VISION_LIBS_UNSUPPORTED);
    gray.data = storage + 1;
    assert(evl_ppa_try_fill(context, &gray, NULL, 0) == ESP_VISION_LIBS_UNSUPPORTED);
    gray.data = storage;
    assert(!registrations && !accounting && storage[0] == 0xa5);

    const esp_vision_libs_rect_t clipped = {-20, 24, WIDTH + 40, HEIGHT};
    /* Nonneutral board fixture RGB (23, 113, 227) packs to 0x139c. */
    assert(evl_ppa_try_fill(context, &rgb, &clipped, 0x139c) == ESP_VISION_LIBS_OK);
    assert(registrations == 1 && fills == 1 && syncs == 1 && accounting == 1);
    for (size_t i = 0; i < sizeof(storage); ++i) {
        const bool pixel = i >= 24 * WIDTH * 2 && i < 2 * WIDTH * HEIGHT;
        assert(storage[i] == (pixel ? (i % 2 ? 0x13 : 0x9c) : 0xa5));
    }

    evl_ppa_camera_reserve();
    assert(!driver.live && unregistrations == 1);
    assert(evl_ppa_try_fill(context, &gray, NULL, 0) == ESP_VISION_LIBS_UNSUPPORTED);
    assert(registrations == 1 && fills == 1 && accounting == 1);
    evl_ppa_camera_release(true);

    fail_register = true;
    assert(evl_ppa_try_fill(context, &gray, NULL, 0) == ESP_VISION_LIBS_UNSUPPORTED);
    fail_register = false;
    fail_submit = true;
    assert(evl_ppa_try_fill(context, &gray, NULL, 0) == ESP_VISION_LIBS_UNSUPPORTED);
    assert(storage[0] == 0xa5 && registrations == 2 && fills == 1);
    fail_submit = false;

    pthread_t worker, camera;
    atomic_store(&hold_dma, true);
    atomic_store(&entered_dma, false);
    assert(pthread_create(&worker, NULL, fill_in_worker, &gray) == 0);
    while (!atomic_load(&entered_dma)) {
        sched_yield();
    }
    assert(pthread_create(&camera, NULL, start_camera, NULL) == 0);
    while (!atomic_load(&camera_waiting)) {
        sched_yield();
    }
    assert(evl_ppa_try_fill(context, &rgb, NULL, 0) == ESP_VISION_LIBS_UNSUPPORTED);
    atomic_store(&hold_dma, false);
    assert(pthread_join(worker, NULL) == 0 && pthread_join(camera, NULL) == 0);
    /* The worker gets its own driver client before the camera takes over. */
    assert(registrations == 3 && unregistrations == 3 && fills == 2 && syncs == 2);
    for (size_t i = 0; i < WIDTH * HEIGHT; ++i) {
        assert(storage[i] == 73);
    }
    assert(storage[WIDTH * HEIGHT] == 0x9c && storage[2 * WIDTH * HEIGHT] == 0xa5);
    assert(evl_ppa_try_fill(context, &gray, NULL, 0) == ESP_VISION_LIBS_UNSUPPORTED);

    evl_ppa_camera_release(true);
    geometry_and_blend();
    assert(evl_ppa_try_fill(context, &gray, NULL, 9) == ESP_VISION_LIBS_OK);
    evl_ppa_camera_reserve();
    evl_ppa_camera_release(false);
    evl_ppa_camera_release(true);
    assert(evl_ppa_try_fill(context, &gray, NULL, 0) == ESP_VISION_LIBS_UNSUPPORTED);
    assert(storage[0] == 9);
    return 0;
}
'''


class PpaFillTests(unittest.TestCase):
    def test_p4_cache_policy_and_paired_gray_fill(self):
        for speed in (200, 250):
            with self.subTest(psram_mhz=speed):
                self._run_fixture(['-DCONFIG_IDF_TARGET_ESP32P4=1', f'-DCONFIG_SPIRAM_SPEED={speed}'])

    def test_fill_geometry_driver_failures_and_camera_priority(self):
        self._run_fixture([])

    def _run_fixture(self, definitions):
        compiler = shutil.which('cc')
        if not compiler:
            self.skipTest('native C compiler unavailable')
        with tempfile.TemporaryDirectory() as directory:
            temporary = Path(directory)
            (temporary / 'ppa_idf_mock.h').write_text(IDF_HEADERS)
            for header in (
                'sdkconfig.h', 'driver/ppa.h', 'esp_cache.h', 'esp_heap_caps.h', 'esp_memory_utils.h',
                'esp_private/esp_cache_private.h', 'freertos/FreeRTOS.h', 'freertos/task.h', 'hal/efuse_hal.h',
            ):
                header_path = temporary / header
                header_path.parent.mkdir(parents=True, exist_ok=True)
                header_path.write_text('#include "ppa_idf_mock.h"\n')
            fixture = temporary / 'fixture.c'
            executable = temporary / 'fixture'
            fixture.write_text(FIXTURE)
            result = subprocess.run([
                compiler, *definitions, '-std=c11', '-Wall', '-Wextra', '-Werror', '-pthread',
                '-DCONFIG_ESP_VISION_LIBS_PPA_FILL=1', '-DCONFIG_ESP_VISION_LIBS_PPA_SRM=1',
                '-DCONFIG_ESP_VISION_LIBS_PPA_BLEND=1',
                '-I', str(temporary), '-I', str(LIBS / 'include'), '-I', str(BACKEND),
                '-I', str(LIBS / 'src'), '-I', str(LIBS / 'src/port'),
                str(fixture), str(BACKEND / 'evl_ppa.c'), '-o', str(executable),
            ], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            result = subprocess.run([str(executable)], capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stderr)
