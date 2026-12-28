# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise DevKitC camera and display error paths against deterministic drivers."""
import unittest
from pathlib import Path

from tools.tests import test_camera_shutdown
from tools.tests.test_ov2710_lifecycle import function

BOARD = Path(__file__).resolve().parents[2] / 'boards/ESP32_S3_DEVKITC_UVC'
CAMERA = (BOARD / 'camera.c').read_text()

COMMON = r'''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
typedef int esp_err_t;
enum { ESP_OK, ESP_ERR_INVALID_STATE, ESP_ERR_NOT_FOUND, ESP_ERR_NO_MEM, ESP_ERR_TIMEOUT,
       ESP_ERR_NOT_FINISHED, ESP_ERR_INVALID_ARG, STOP_FAILED, CLOSE_FAILED, START_FAILED };
#define pdMS_TO_TICKS(ms) (ms)
'''

STREAM = r'''
typedef unsigned EventBits_t;
typedef void *uvc_host_stream_hdl_t;
typedef struct { int type; } uvc_host_stream_event_data_t;
typedef struct {
    int type;
    struct { int dev_addr, uvc_stream_index, frame_info_num; } device_connected;
} uvc_host_driver_event_data_t;
typedef struct { unsigned h_res, v_res, default_interval; } uvc_host_frame_info_t;
typedef struct { unsigned h_res, v_res, fps, format; } uvc_host_stream_format_t;
typedef struct {
    void (*event_cb)(const uvc_host_stream_event_data_t *, void *);
    void *frame_cb, *user_ctx;
    struct { int dev_addr, vid, pid, uvc_stream_index; } usb;
    uvc_host_stream_format_t vs_format;
    struct { int number_of_frame_buffers, frame_size, frame_heap_caps, number_of_urbs, urb_size; } advanced;
} uvc_host_stream_config_t;
#define UVC_HOST_DRIVER_EVENT_DEVICE_CONNECTED 1
#define UVC_HOST_DEVICE_DISCONNECTED 2
#define UVC_HOST_ANY_VID 0
#define UVC_HOST_ANY_PID 0
#define UVC_VS_FORMAT_MJPEG 1
#define ESP_VISION_UVC_INTERVAL_TO_FPS(i) 30
#define MALLOC_CAP_8BIT 1
#define MALLOC_CAP_SPIRAM 2
#define ESP_VISION_UVC_EVT_CONNECTED 1
#define esp_vision_uvc_frame_cb NULL
#define esp_vision_uvc_ensure_host_installed() ESP_OK
#define esp_vision_camera_is_vm_task() true
#define esp_vision_camera_set_defaults() ((void)0)
#define esp_vision_debug_printf(...) ((void)0)
#define esp_vision_camera_invalidate_observed_frame() ((void)0)
#define esp_vision_jpeg_decode_deinit() ((void)0)
#define ESP_LOGE(...) ((void)0)
#define heap_caps_malloc(n, caps) malloc(n)
#define xSemaphoreTake(...) ((void)0)
#define xSemaphoreGive(...) ((void)0)
#define xEventGroupSetBits(group, bits) (events |= (bits))
#define xEventGroupClearBits(group, bits) (events &= ~(bits))
#define xEventGroupWaitBits(...) events
typedef void *SemaphoreHandle_t;
typedef void *EventGroupHandle_t;
typedef int esp_vision_libs_pixel_format_t;
#define ESP_VISION_LIBS_RGB565_LE 1
static unsigned events, opens, closes, stops;
static int stop_error, close_error, start_error, open_error;
static bool unplug_on_start;
static void *context;
static void unplug(void *ctx);
static int esp_vision_uvc_select_mjpeg_mode(unsigned w, unsigned h, uvc_host_frame_info_t *mode) {
    *mode = (uvc_host_frame_info_t){w, h, 1};
    return ESP_OK;
}
static int uvc_host_stream_open(const uvc_host_stream_config_t *cfg, int ticks, void **handle) {
    assert(ticks && cfg->usb.dev_addr == 1 && opens == closes);
    if (open_error) return open_error;
    context = cfg->user_ctx;
    *handle = &opens;
    ++opens;
    return ESP_OK;
}
static int uvc_host_stream_format_select(void *handle, uvc_host_stream_format_t *fmt) {
    assert(handle && fmt->h_res);
    return ESP_OK;
}
static int uvc_host_stream_start(void *handle) {
    assert(handle);
    if (unplug_on_start) unplug(context);
    return start_error;
}
static int uvc_host_stream_stop(void *handle) {
    assert(handle);
    ++stops;
    return stop_error;
}
static int uvc_host_stream_close(void *handle) {
    assert(handle);
    if (!close_error) ++closes;
    return close_error;
}
'''

CASES = r'''
static void plug(void) {
    uvc_host_driver_event_data_t event = {.type = UVC_HOST_DRIVER_EVENT_DEVICE_CONNECTED,
                                         .device_connected = {1, 0, 1}};
    esp_vision_uvc_driver_event_cb(&event, NULL);
}
static void unplug(void *ctx) {
    uvc_host_stream_event_data_t event = {.type = UVC_HOST_DEVICE_DISCONNECTED};
    esp_vision_uvc_stream_event_cb(&event, ctx);
}
int main(void) {
    s_uvc.state_lock = s_uvc.jpeg_lock = &opens;
    plug();
    assert(esp_vision_camera_init() == ESP_OK && esp_vision_camera_is_ready());
    void *old = context;
    unplug(old);
    assert(!esp_vision_camera_is_ready());
    plug();
    assert(esp_vision_camera_init() == ESP_OK && esp_vision_camera_is_ready());
    assert(opens == 2 && closes == 1 && stops == 0);
    unplug(old);
    assert(esp_vision_camera_is_ready());

    close_error = CLOSE_FAILED;
    assert(esp_vision_camera_shutdown() == CLOSE_FAILED);
    assert(s_uvc.stream && s_uvc.jpeg_buf && !esp_vision_camera_is_ready());
    assert(esp_vision_camera_init() == CLOSE_FAILED && opens == 2);
    close_error = ESP_OK;
    assert(esp_vision_camera_shutdown() == ESP_OK && !s_uvc.stream && !s_uvc.jpeg_buf);
    assert(stops == 1 && closes == 2);

    assert(esp_vision_camera_init() == ESP_OK);
    open_error = ESP_ERR_NOT_FOUND;
    assert(esp_vision_uvc_open_and_start(640, 480) == ESP_ERR_NOT_FOUND);
    assert(!esp_vision_camera_is_ready() && s_camera.width == 320);
    open_error = ESP_OK;
    start_error = START_FAILED;
    close_error = CLOSE_FAILED;
    assert(esp_vision_camera_init() == CLOSE_FAILED && s_uvc.stream);
    start_error = close_error = ESP_OK;
    assert(esp_vision_camera_init() == ESP_OK && esp_vision_camera_is_ready());
    stop_error = STOP_FAILED;
    assert(esp_vision_camera_shutdown() == STOP_FAILED && !s_uvc.stream);
    stop_error = ESP_OK;

    unplug_on_start = true;
    assert(esp_vision_camera_init() == ESP_ERR_NOT_FOUND && !s_uvc.stream);
    assert(!s_uvc.jpeg_buf && opens == closes);
    unplug_on_start = false;
    plug();
    assert(esp_vision_camera_shutdown() == ESP_OK);
    assert(esp_vision_camera_init() == ESP_OK && esp_vision_camera_is_ready());
    assert(esp_vision_camera_shutdown() == ESP_OK && opens == closes);
    return 0;
}
'''


class DevkitLifecycleTests(unittest.TestCase):
    compile_run = test_camera_shutdown.CameraShutdownTests.compile_run

    def test_replug_and_stream_ownership(self):
        code = [COMMON, STREAM, (BOARD / 'boardconfig.h').read_text(),
                CAMERA[CAMERA.index('typedef struct {'):CAMERA.index('static const char *TAG')],
                CAMERA[CAMERA.index('static esp_vision_uvc_bus_t s_uvc;'):CAMERA.index('static void esp_vision_camera_set_defaults')]]
        for signature in ('static bool esp_vision_uvc_connected(', 'static void esp_vision_uvc_driver_event_cb(',
                          'static void esp_vision_uvc_stream_event_cb(', 'static esp_err_t esp_vision_uvc_close_stream(',
                          'static void esp_vision_uvc_release_buffers(', 'bool esp_vision_camera_is_ready(',
                          'static esp_err_t esp_vision_uvc_open_and_start(', 'esp_err_t esp_vision_camera_init(',
                          'esp_err_t esp_vision_camera_shutdown('):
            code.append(function(CAMERA, signature))
        self.compile_run('\n'.join(code + [CASES]))

    def test_host_rollback(self):
        self.compile_run(COMMON + r'''
typedef uint32_t TickType_t;
#define USB_HOST_LIB_EVENT_FLAGS_ALL_FREE 2
static unsigned ticks, uninstalls;
static bool stuck;
static int usb_host_device_free_all(void) { return ESP_ERR_NOT_FINISHED; }
static unsigned xTaskGetTickCount(void) { return ticks; }
static int usb_host_lib_handle_events(int delay, uint32_t *flags) {
    ticks += delay;
    if (stuck || ticks < 150) return ESP_ERR_TIMEOUT;
    *flags = USB_HOST_LIB_EVENT_FLAGS_ALL_FREE;
    return ESP_OK;
}
static int usb_host_uninstall(void) {
    assert(ticks >= 150 && !stuck);
    return ++uninstalls == 1 ? ESP_ERR_INVALID_STATE : ESP_OK;
}
''' + function(CAMERA, 'static esp_err_t esp_vision_usb_host_uninstall(') + r'''
int main(void) {
    assert(esp_vision_usb_host_uninstall() == ESP_ERR_INVALID_STATE && ticks == 150);
    stuck = true;
    assert(esp_vision_usb_host_uninstall() == ESP_ERR_TIMEOUT && uninstalls == 1);
    stuck = false;
    assert(esp_vision_usb_host_uninstall() == ESP_OK && uninstalls == 2);
    return 0;
}
''')

    def test_lcd_setup_rolls_back_each_step(self):
        source = (BOARD / 'display.c').read_text()
        self.compile_run(COMMON + (BOARD / 'boardconfig.h').read_text() + r'''
typedef struct { void *draw_bitmap; } *esp_lcd_panel_handle_t;
typedef void *esp_lcd_panel_io_handle_t;
typedef struct { int sclk_io_num, mosi_io_num, miso_io_num, quadwp_io_num, quadhd_io_num, max_transfer_sz; } spi_bus_config_t;
typedef struct { int dc_gpio_num, cs_gpio_num, pclk_hz, lcd_cmd_bits, lcd_param_bits, spi_mode, trans_queue_depth; } esp_lcd_panel_io_spi_config_t;
typedef struct { int reset_gpio_num, rgb_ele_order, bits_per_pixel; } esp_lcd_panel_dev_config_t;
#define LCD_RGB_ELEMENT_ORDER_RGB 0
static bool s_spi_bus_ready;
static void *s_io_handle, *s_st7789_draw_bitmap;
static uint16_t s_dma_bounce_buf[1];
static int step, failed, released;
static int command(void) { return ++step == failed ? 123 : ESP_OK; }
#define spi_bus_initialize(host, cfg, dma) ((void)(cfg), command())
#define esp_lcd_new_panel_io_spi(bus, cfg, io) ((void)(cfg), *(io) = &step, command())
#define esp_lcd_new_panel_st7789(io, cfg, panel) ((void)(cfg), *(panel) = calloc(1, sizeof(**(panel))), command())
#define esp_lcd_panel_reset(panel) command()
#define esp_lcd_panel_init(panel) command()
#define esp_lcd_panel_invert_color(panel, flag) command()
#define esp_lcd_panel_swap_xy(panel, flag) command()
#define esp_lcd_panel_mirror(panel, x, y) command()
#define esp_lcd_panel_disp_on_off(panel, flag) command()
#define esp_vision_st7789_draw_bitmap_chunked (&step)
#define esp_lcd_panel_del(panel) (free(panel), ++released)
#define esp_lcd_panel_io_del(io) (++released)
#define spi_bus_free(host) (++released)
''' + function(source, 'esp_err_t esp_vision_board_display_init_panel(') + r'''
int main(void) {
    esp_lcd_panel_handle_t panel;
    esp_lcd_panel_io_handle_t io;
    for (failed = 4; failed <= 9; ++failed) {
        step = released = 0;
        assert(esp_vision_board_display_init_panel(320, 240, &io, &panel) == 123);
        assert(step == failed && released == 3 && !panel && !io);
        assert(!s_st7789_draw_bitmap && !s_io_handle && !s_spi_bus_ready);
    }
    failed = step = 0;
    assert(esp_vision_board_display_init_panel(320, 240, &io, &panel) == ESP_OK);
    assert(step == 9 && io && panel && panel->draw_bitmap == &step);
    free(panel);
    return 0;
}
''')
