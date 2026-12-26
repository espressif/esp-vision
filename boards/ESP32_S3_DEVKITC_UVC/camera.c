/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "camera.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"
#include "freertos/idf_additions.h"
#include "usb/usb_host.h"
#include "usb/uvc_host.h"

#include "boardconfig.h"
#include "debug.h"
#include "jpeg.h"

#define ESP_VISION_UVC_EVT_CONNECTED    BIT0
#define ESP_VISION_UVC_EVT_DISCONNECTED BIT1
#define ESP_VISION_UVC_INTERVAL_TO_FPS(interval) ((interval) != 0 ? (10000000.0f / (float)(interval)) : 0.0f)

typedef struct {
    bool host_installed;
    bool device_present;
    bool frame_list_loaded;
    uint8_t dev_addr;
    uint8_t stream_index;
    size_t expected_frame_info_num;
    size_t frame_info_num;
    uvc_host_frame_info_t *frame_info;
    uvc_host_stream_hdl_t stream;
    bool streaming;
    uint32_t stream_width;
    uint32_t stream_height;

    uint8_t *jpeg_buf;
    size_t jpeg_buf_cap;
    size_t jpeg_len;
    uint32_t jpeg_seq;
    uint32_t consumed_seq;

    SemaphoreHandle_t state_lock;
    SemaphoreHandle_t jpeg_lock;
    SemaphoreHandle_t frame_sem;
    EventGroupHandle_t events;
} esp_vision_uvc_bus_t;

typedef struct {
    bool initialized;
    bool hmirror;
    bool vflip;
    uint32_t raw_input_width;
    uint32_t raw_input_height;
    uint32_t active_input_width;
    uint32_t active_input_height;
    uint32_t active_input_offset_x;
    uint32_t active_input_offset_y;
    uint32_t width;
    uint32_t height;
    esp_vision_libs_pixel_format_t output_pixfmt;
} esp_vision_camera_context_t;

static const char *TAG = "esp_vision_uvc_cam";

static volatile bool s_usb_host_teardown;
static esp_vision_uvc_bus_t s_uvc;
static esp_vision_camera_context_t s_camera = {
    .width = ESP_VISION_CAMERA_OUTPUT_QVGA_WIDTH,
    .height = ESP_VISION_CAMERA_OUTPUT_QVGA_HEIGHT,
    .output_pixfmt = ESP_VISION_LIBS_RGB565_LE,
};

static void esp_vision_camera_set_dimensions(uint32_t width, uint32_t height, uint32_t raw_w, uint32_t raw_h)
{
    s_camera.raw_input_width = raw_w;
    s_camera.raw_input_height = raw_h;
    s_camera.active_input_width = raw_w;
    s_camera.active_input_height = raw_h;
    s_camera.active_input_offset_x = 0;
    s_camera.active_input_offset_y = 0;
    s_camera.width = width;
    s_camera.height = height;
}

static void esp_vision_camera_set_defaults(void)
{
    esp_vision_camera_set_dimensions(ESP_VISION_CAMERA_OUTPUT_QVGA_WIDTH,
                                     ESP_VISION_CAMERA_OUTPUT_QVGA_HEIGHT,
                                     ESP_VISION_CAMERA_OUTPUT_QVGA_WIDTH,
                                     ESP_VISION_CAMERA_OUTPUT_QVGA_HEIGHT);
    s_camera.output_pixfmt = ESP_VISION_LIBS_RGB565_LE;
    s_camera.hmirror = false;
    s_camera.vflip = false;
}

static size_t esp_vision_camera_bpp(esp_vision_libs_pixel_format_t pixfmt)
{
    switch (pixfmt) {
    case ESP_VISION_LIBS_GRAY8:
        return sizeof(uint8_t);
    case ESP_VISION_LIBS_RGB565_LE:
        return sizeof(uint16_t);
    default:
        return 0;
    }
}

static size_t esp_vision_camera_output_size(uint32_t width, uint32_t height, esp_vision_libs_pixel_format_t pixfmt)
{
    return (size_t)width * (size_t)height * esp_vision_camera_bpp(pixfmt);
}

static void esp_vision_usb_host_lib_task(void *arg)
{
    TaskHandle_t caller = (TaskHandle_t)arg;
    const usb_host_config_t host_config = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LOWMED,
        .fifo_settings_custom = {
            .nptx_fifo_lines = 56,
            .ptx_fifo_lines = 72,
            .rx_fifo_lines = 72,
        },
    };

    esp_err_t ret = usb_host_install(&host_config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "usb_host_install failed: %s", esp_err_to_name(ret));
        xTaskNotify(caller, (uint32_t)ret, eSetValueWithOverwrite);
        vTaskDelete(NULL);
        return;
    }

    xTaskNotify(caller, (uint32_t)ESP_OK, eSetValueWithOverwrite);

    while (!s_usb_host_teardown) {
        uint32_t event_flags = 0;
        ret = usb_host_lib_handle_events(pdMS_TO_TICKS(50), &event_flags);
        if (ret != ESP_OK) {
            continue;
        }
        if (event_flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            (void)usb_host_device_free_all();
        }
    }

    (void)usb_host_device_free_all();
    (void)usb_host_uninstall();
    xTaskNotify(caller, 0, eSetValueWithOverwrite);
    vTaskDelete(NULL);
}

static void esp_vision_uvc_driver_event_cb(const uvc_host_driver_event_data_t *event, void *user_ctx)
{
    (void)user_ctx;
    if ((event == NULL) || (event->type != UVC_HOST_DRIVER_EVENT_DEVICE_CONNECTED)) {
        return;
    }

    xSemaphoreTake(s_uvc.state_lock, portMAX_DELAY);
    s_uvc.dev_addr = event->device_connected.dev_addr;
    s_uvc.stream_index = event->device_connected.uvc_stream_index;
    s_uvc.expected_frame_info_num = event->device_connected.frame_info_num;
    s_uvc.frame_list_loaded = false;
    s_uvc.device_present = true;
    xSemaphoreGive(s_uvc.state_lock);

    xEventGroupClearBits(s_uvc.events, ESP_VISION_UVC_EVT_DISCONNECTED);
    xEventGroupSetBits(s_uvc.events, ESP_VISION_UVC_EVT_CONNECTED);
}

static void esp_vision_uvc_stream_event_cb(const uvc_host_stream_event_data_t *event, void *user_ctx)
{
    (void)user_ctx;
    if (event == NULL) {
        return;
    }

    if (event->type == UVC_HOST_DEVICE_DISCONNECTED) {
        xSemaphoreTake(s_uvc.state_lock, portMAX_DELAY);
        s_uvc.device_present = false;
        s_uvc.streaming = false;
        s_uvc.frame_list_loaded = false;
        xSemaphoreGive(s_uvc.state_lock);

        xEventGroupClearBits(s_uvc.events, ESP_VISION_UVC_EVT_CONNECTED);
        xEventGroupSetBits(s_uvc.events, ESP_VISION_UVC_EVT_DISCONNECTED);
        if (s_uvc.frame_sem != NULL) {
            xSemaphoreGive(s_uvc.frame_sem);
        }
    }
}

static bool esp_vision_uvc_frame_cb(const uvc_host_frame_t *frame, void *user_ctx)
{
    (void)user_ctx;
    if ((frame == NULL) || (frame->data == NULL) || (frame->data_len < 4)) {
        return true;
    }
    if ((s_uvc.jpeg_buf == NULL) || (frame->data_len > s_uvc.jpeg_buf_cap)) {
        return true;
    }

    /* Non-blocking lock: never stall the UVC background task while VM decodes. */
    if (xSemaphoreTake(s_uvc.jpeg_lock, 0) == pdTRUE) {
        memcpy(s_uvc.jpeg_buf, frame->data, frame->data_len);
        s_uvc.jpeg_len = frame->data_len;
        s_uvc.jpeg_seq++;
        xSemaphoreGive(s_uvc.jpeg_lock);
        xSemaphoreGive(s_uvc.frame_sem);
    }

    return true;
}

static esp_err_t esp_vision_uvc_ensure_host_installed(void)
{
    if (s_uvc.host_installed) {
        return ESP_OK;
    }

    if (s_uvc.state_lock == NULL) {
        s_uvc.state_lock = xSemaphoreCreateMutex();
    }
    if (s_uvc.jpeg_lock == NULL) {
        s_uvc.jpeg_lock = xSemaphoreCreateMutex();
    }
    if (s_uvc.frame_sem == NULL) {
        s_uvc.frame_sem = xSemaphoreCreateBinary();
    }
    if (s_uvc.events == NULL) {
        s_uvc.events = xEventGroupCreate();
    }
    if (s_uvc.jpeg_buf == NULL) {
        s_uvc.jpeg_buf_cap = ESP_VISION_CAMERA_UVC_MAX_JPEG_BYTES;
        s_uvc.jpeg_buf = (uint8_t *)heap_caps_malloc(s_uvc.jpeg_buf_cap,
                                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_uvc.jpeg_buf == NULL) {
            s_uvc.jpeg_buf = (uint8_t *)heap_caps_malloc(s_uvc.jpeg_buf_cap, MALLOC_CAP_8BIT);
        }
    }

    if ((s_uvc.state_lock == NULL) || (s_uvc.jpeg_lock == NULL) ||
            (s_uvc.frame_sem == NULL) || (s_uvc.events == NULL) ||
            (s_uvc.jpeg_buf == NULL)) {
        return ESP_ERR_NO_MEM;
    }

    s_usb_host_teardown = false;
    if (xTaskCreatePinnedToCore(esp_vision_usb_host_lib_task,
                                "ev_usb_host",
                                4096,
                                xTaskGetCurrentTaskHandle(),
                                5,
                                NULL,
                                0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    uint32_t notify_val = (uint32_t)ESP_FAIL;
    xTaskNotifyWait(0, UINT32_MAX, &notify_val, portMAX_DELAY);
    esp_err_t ret = (esp_err_t)notify_val;
    if (ret != ESP_OK) {
        return ret;
    }

    const uvc_host_driver_config_t uvc_cfg = {
        .driver_task_stack_size = 5 * 1024,
        .driver_task_priority = 6,
        .xCoreID = 0,
        .create_background_task = true,
        .event_cb = esp_vision_uvc_driver_event_cb,
        .user_ctx = NULL,
    };
    ret = uvc_host_install(&uvc_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "uvc_host_install failed: %s", esp_err_to_name(ret));
        s_usb_host_teardown = true;
        (void)xTaskNotifyWait(0, UINT32_MAX, &notify_val, pdMS_TO_TICKS(2000));
        return ret;
    }

    s_uvc.host_installed = true;
    return ESP_OK;
}

static esp_err_t esp_vision_uvc_load_frame_list(void)
{
    xSemaphoreTake(s_uvc.state_lock, portMAX_DELAY);
    bool present = s_uvc.device_present;
    bool loaded = s_uvc.frame_list_loaded;
    uint8_t dev_addr = s_uvc.dev_addr;
    uint8_t stream_index = s_uvc.stream_index;
    size_t count = s_uvc.expected_frame_info_num;
    xSemaphoreGive(s_uvc.state_lock);

    if (!present) {
        return ESP_ERR_NOT_FOUND;
    }
    if (loaded && (s_uvc.frame_info != NULL) && (s_uvc.frame_info_num > 0)) {
        return ESP_OK;
    }
    if (count == 0) {
        esp_err_t qret = uvc_host_get_frame_list(dev_addr, stream_index, NULL, &count);
        if ((qret != ESP_OK) || (count == 0)) {
            return (qret == ESP_OK) ? ESP_ERR_NOT_FOUND : qret;
        }
    }

    uvc_host_frame_info_t *raw_list = (uvc_host_frame_info_t *)calloc(count, sizeof(uvc_host_frame_info_t));
    if (raw_list == NULL) {
        return ESP_ERR_NO_MEM;
    }

    size_t fetched = count;
    esp_err_t ret = uvc_host_get_frame_list(dev_addr,
                                            stream_index,
                                            (uvc_host_frame_info_t (*)[])raw_list,
                                            &fetched);
    if (ret != ESP_OK) {
        free(raw_list);
        return ret;
    }

    xSemaphoreTake(s_uvc.state_lock, portMAX_DELAY);
    free(s_uvc.frame_info);
    s_uvc.frame_info = raw_list;
    s_uvc.frame_info_num = fetched;
    s_uvc.frame_list_loaded = true;
    xSemaphoreGive(s_uvc.state_lock);

    return ESP_OK;
}

/*
 * Match an MJPEG mode that either equals (target_w, target_h) or is a 2x/4x/8x
 * multiple supported directly by esp_new_jpeg's hardware-accelerated SIMD scaler.
 */
static esp_err_t esp_vision_uvc_select_mjpeg_mode(uint32_t target_w,
                                                  uint32_t target_h,
                                                  uvc_host_frame_info_t *out_mode)
{
    esp_err_t ret = esp_vision_uvc_load_frame_list();
    if (ret != ESP_OK) {
        return ret;
    }

    xSemaphoreTake(s_uvc.state_lock, portMAX_DELAY);
    bool found = false;
    uint32_t best_scale = UINT32_MAX;
    uvc_host_frame_info_t best = { 0 };

    for (size_t i = 0; i < s_uvc.frame_info_num; i++) {
        const uvc_host_frame_info_t *fi = &s_uvc.frame_info[i];
        if (fi->format != UVC_VS_FORMAT_MJPEG) {
            continue;
        }
        static const uint32_t scales[] = { 1, 2, 4, 8 };
        for (size_t s = 0; s < (sizeof(scales) / sizeof(scales[0])); s++) {
            uint32_t scale = scales[s];
            if ((fi->h_res == target_w * scale) && (fi->v_res == target_h * scale)) {
                if (scale < best_scale) {
                    best_scale = scale;
                    best = *fi;
                    found = true;
                }
            }
        }
    }
    xSemaphoreGive(s_uvc.state_lock);

    if (!found) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    *out_mode = best;
    return ESP_OK;
}

static void esp_vision_uvc_close_stream(void)
{
    xSemaphoreTake(s_uvc.state_lock, portMAX_DELAY);
    uvc_host_stream_hdl_t stream = s_uvc.stream;
    bool was_streaming = s_uvc.streaming;
    s_uvc.stream = NULL;
    s_uvc.streaming = false;
    s_uvc.stream_width = 0;
    s_uvc.stream_height = 0;
    xSemaphoreGive(s_uvc.state_lock);

    if (stream != NULL) {
        if (was_streaming) {
            (void)uvc_host_stream_stop(stream);
        }
        (void)uvc_host_stream_close(stream);
    }
}

static esp_err_t esp_vision_uvc_open_and_start(uint32_t target_w, uint32_t target_h)
{
    esp_err_t ret = esp_vision_uvc_ensure_host_installed();
    if (ret != ESP_OK) {
        return ret;
    }

    if (!s_uvc.device_present) {
        EventBits_t bits = xEventGroupWaitBits(s_uvc.events,
                                               ESP_VISION_UVC_EVT_CONNECTED,
                                               pdFALSE,
                                               pdFALSE,
                                               pdMS_TO_TICKS(ESP_VISION_CAMERA_UVC_CONNECT_TIMEOUT_MS));
        if ((bits & ESP_VISION_UVC_EVT_CONNECTED) == 0) {
            esp_vision_debug_printf("[esp-vision] uvc camera not detected within %u ms\r\n",
                                    (unsigned)ESP_VISION_CAMERA_UVC_CONNECT_TIMEOUT_MS);
            return ESP_ERR_NOT_FOUND;
        }
    }

    uvc_host_frame_info_t mode = { 0 };
    ret = esp_vision_uvc_select_mjpeg_mode(target_w, target_h, &mode);
    if (ret != ESP_OK) {
        return ret;
    }

    /* If an active stream already matches the negotiated UVC MJPEG mode, reuse it. */
    if ((s_uvc.stream != NULL) && s_uvc.streaming &&
            (s_uvc.stream_width == mode.h_res) && (s_uvc.stream_height == mode.v_res)) {
        esp_vision_camera_set_dimensions(target_w, target_h, mode.h_res, mode.v_res);
        return ESP_OK;
    }

    esp_vision_uvc_close_stream();

    xSemaphoreTake(s_uvc.jpeg_lock, portMAX_DELAY);
    s_uvc.jpeg_len = 0;
    s_uvc.consumed_seq = s_uvc.jpeg_seq;
    xSemaphoreGive(s_uvc.jpeg_lock);
    (void)xSemaphoreTake(s_uvc.frame_sem, 0);

    xSemaphoreTake(s_uvc.state_lock, portMAX_DELAY);
    uint8_t dev_addr = s_uvc.dev_addr;
    uint8_t stream_index = s_uvc.stream_index;
    xSemaphoreGive(s_uvc.state_lock);

    const uvc_host_stream_config_t stream_cfg = {
        .event_cb = esp_vision_uvc_stream_event_cb,
        .frame_cb = esp_vision_uvc_frame_cb,
        .user_ctx = NULL,
        .usb = {
            .dev_addr = dev_addr,
            .vid = UVC_HOST_ANY_VID,
            .pid = UVC_HOST_ANY_PID,
            .uvc_stream_index = stream_index,
        },
        .vs_format = {
            .h_res = mode.h_res,
            .v_res = mode.v_res,
            .fps = ESP_VISION_UVC_INTERVAL_TO_FPS(mode.default_interval),
            .format = UVC_VS_FORMAT_MJPEG,
        },
        .advanced = {
            .number_of_frame_buffers = ESP_VISION_CAMERA_UVC_FRAME_BUFFERS,
            .frame_size = ESP_VISION_CAMERA_UVC_MAX_JPEG_BYTES,
            .frame_heap_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
            .number_of_urbs = ESP_VISION_CAMERA_UVC_NUM_URBS,
            .urb_size = ESP_VISION_CAMERA_UVC_URB_SIZE,
        },
    };

    uvc_host_stream_hdl_t stream = NULL;
    ret = uvc_host_stream_open(&stream_cfg, pdMS_TO_TICKS(5000), &stream);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "uvc_host_stream_open failed: %s", esp_err_to_name(ret));
        return ret;
    }

    uvc_host_stream_format_t fmt = stream_cfg.vs_format;
    ret = uvc_host_stream_format_select(stream, &fmt);
    if (ret != ESP_OK) {
        (void)uvc_host_stream_close(stream);
        return ret;
    }

    ret = uvc_host_stream_start(stream);
    if (ret != ESP_OK) {
        (void)uvc_host_stream_close(stream);
        return ret;
    }

    xSemaphoreTake(s_uvc.state_lock, portMAX_DELAY);
    s_uvc.stream = stream;
    s_uvc.streaming = true;
    s_uvc.stream_width = mode.h_res;
    s_uvc.stream_height = mode.v_res;
    xSemaphoreGive(s_uvc.state_lock);

    esp_vision_camera_set_dimensions(target_w, target_h, mode.h_res, mode.v_res);
    return ESP_OK;
}

static bool esp_vision_uvc_extract_jpeg_slice(const uint8_t *buf,
                                              size_t len,
                                              const uint8_t **jpeg_ptr,
                                              size_t *jpeg_size)
{
    if ((buf == NULL) || (len < 4)) {
        return false;
    }

    // A UVC buffer can contain multiple padded MJPEG images. Start a new
    // candidate only after an EOI, so an embedded thumbnail cannot replace
    // its enclosing image. Keep the last complete pair if the tail is partial.
    const uint8_t *start = NULL;
    bool complete = false;
    *jpeg_ptr = NULL;
    const uint8_t *limit = buf + len;
    const uint8_t *p = buf;
    while (p < limit - 1) {
        p = memchr(p, 0xFF, (size_t)(limit - 1 - p));
        if (!p) {
            break;
        }
        if (p[1] == 0xD8 && (!start || complete)) {
            start = p;
            complete = false;
        } else if (p[1] == 0xD9 && start) {
            complete = true;
            *jpeg_ptr = start;
            *jpeg_size = (size_t)(p + 2 - start);
        }
        ++p;
    }
    return *jpeg_ptr != NULL;
}

static void esp_vision_apply_flip_mirror(uint8_t *pixels,
                                         uint32_t width,
                                         uint32_t height,
                                         esp_vision_libs_pixel_format_t pixfmt,
                                         bool hmirror,
                                         bool vflip)
{
    if ((!hmirror && !vflip) || (pixels == NULL) || (width == 0) || (height == 0)) {
        return;
    }

    if (pixfmt == ESP_VISION_LIBS_RGB565_LE) {
        uint16_t *p16 = (uint16_t *)pixels;
        if (hmirror && vflip) {
            size_t total = (size_t)width * (size_t)height;
            for (size_t i = 0; i < total / 2; i++) {
                uint16_t tmp = p16[i];
                p16[i] = p16[total - 1 - i];
                p16[total - 1 - i] = tmp;
            }
            return;
        }
        if (hmirror) {
            for (uint32_t y = 0; y < height; y++) {
                uint16_t *row = p16 + (size_t)y * width;
                for (uint32_t x = 0; x < width / 2; x++) {
                    uint16_t tmp = row[x];
                    row[x] = row[width - 1 - x];
                    row[width - 1 - x] = tmp;
                }
            }
        }
        if (vflip) {
            for (uint32_t y = 0; y < height / 2; y++) {
                uint16_t *top = p16 + (size_t)y * width;
                uint16_t *bot = p16 + (size_t)(height - 1 - y) * width;
                for (uint32_t x = 0; x < width; x++) {
                    uint16_t tmp = top[x];
                    top[x] = bot[x];
                    bot[x] = tmp;
                }
            }
        }
    } else if (pixfmt == ESP_VISION_LIBS_GRAY8) {
        if (hmirror && vflip) {
            size_t total = (size_t)width * (size_t)height;
            for (size_t i = 0; i < total / 2; i++) {
                uint8_t tmp = pixels[i];
                pixels[i] = pixels[total - 1 - i];
                pixels[total - 1 - i] = tmp;
            }
            return;
        }
        if (hmirror) {
            for (uint32_t y = 0; y < height; y++) {
                uint8_t *row = pixels + (size_t)y * width;
                for (uint32_t x = 0; x < width / 2; x++) {
                    uint8_t tmp = row[x];
                    row[x] = row[width - 1 - x];
                    row[width - 1 - x] = tmp;
                }
            }
        }
        if (vflip) {
            for (uint32_t y = 0; y < height / 2; y++) {
                uint8_t *top = pixels + (size_t)y * width;
                uint8_t *bot = pixels + (size_t)(height - 1 - y) * width;
                for (uint32_t x = 0; x < width; x++) {
                    uint8_t tmp = top[x];
                    top[x] = bot[x];
                    bot[x] = tmp;
                }
            }
        }
    }
}

void esp_vision_camera_init0(void)
{
    if (!esp_vision_camera_is_vm_task()) {
        return;
    }
    esp_vision_camera_invalidate_observed_frame();
    esp_vision_camera_deinit();
    memset(&s_camera, 0, sizeof(s_camera));
    esp_vision_camera_set_defaults();
}

esp_err_t esp_vision_camera_get_framesize_dimensions(esp_vision_camera_framesize_t framesize,
                                                     uint32_t *width,
                                                     uint32_t *height)
{
    if ((width == NULL) || (height == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }

    switch (framesize) {
    case ESP_VISION_CAMERA_FRAMESIZE_QQVGA:
        *width = ESP_VISION_CAMERA_OUTPUT_QQVGA_WIDTH;
        *height = ESP_VISION_CAMERA_OUTPUT_QQVGA_HEIGHT;
        return ESP_OK;
    case ESP_VISION_CAMERA_FRAMESIZE_QVGA:
        *width = ESP_VISION_CAMERA_OUTPUT_QVGA_WIDTH;
        *height = ESP_VISION_CAMERA_OUTPUT_QVGA_HEIGHT;
        return ESP_OK;
    case ESP_VISION_CAMERA_FRAMESIZE_VGA:
        *width = ESP_VISION_CAMERA_OUTPUT_VGA_WIDTH;
        *height = ESP_VISION_CAMERA_OUTPUT_VGA_HEIGHT;
        return ESP_OK;
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
}

esp_err_t esp_vision_camera_init(void)
{
    if (!esp_vision_camera_is_vm_task()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_camera.initialized) {
        return ESP_OK;
    }

    if ((s_camera.width == 0) || (s_camera.height == 0) || (s_camera.output_pixfmt == 0)) {
        esp_vision_camera_set_defaults();
    }

    esp_err_t ret = esp_vision_uvc_open_and_start(s_camera.width, s_camera.height);
    if (ret != ESP_OK) {
        esp_vision_debug_printf("[esp-vision] uvc camera start failed: %s\r\n", esp_err_to_name(ret));
        return ret;
    }

    s_camera.initialized = true;
    esp_vision_debug_printf("[esp-vision] camera started: sensor=0x%04" PRIx32
                            " raw=%" PRIu32 "x%" PRIu32
                            " output=%" PRIu32 "x%" PRIu32
                            " input=mjpeg driver=usb_host_uvc pixfmt=%" PRIu32 "\r\n",
                            (uint32_t)ESP_VISION_CAMERA_SENSOR_ID,
                            s_camera.raw_input_width,
                            s_camera.raw_input_height,
                            s_camera.width,
                            s_camera.height,
                            (uint32_t)s_camera.output_pixfmt);
    return ESP_OK;
}

void esp_vision_camera_deinit(void)
{
    if (!esp_vision_camera_is_vm_task()) {
        return;
    }
    esp_vision_camera_invalidate_observed_frame();
    if (s_camera.initialized || (s_uvc.stream != NULL)) {
        esp_vision_uvc_close_stream();
        s_camera.initialized = false;
    }
    esp_vision_jpeg_decode_deinit();
}

bool esp_vision_camera_is_ready(void)
{
    return s_camera.initialized &&
           s_uvc.device_present &&
           s_uvc.streaming &&
           (s_camera.width != 0) &&
           (s_camera.height != 0);
}

esp_err_t esp_vision_camera_set_pixformat(esp_vision_libs_pixel_format_t pixfmt)
{
    if (!esp_vision_camera_is_vm_task()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (pixfmt != esp_vision_camera_get_pixformat()) {
        esp_vision_camera_invalidate_observed_frame();
    }
    if ((pixfmt != ESP_VISION_LIBS_RGB565_LE) && (pixfmt != ESP_VISION_LIBS_GRAY8)) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    s_camera.output_pixfmt = pixfmt;
    return ESP_OK;
}

esp_vision_libs_pixel_format_t esp_vision_camera_get_pixformat(void)
{
    return s_camera.output_pixfmt;
}

esp_err_t esp_vision_camera_set_framesize(esp_vision_camera_framesize_t framesize)
{
    if (!esp_vision_camera_is_vm_task()) {
        return ESP_ERR_INVALID_STATE;
    }

    uint32_t width = 0;
    uint32_t height = 0;
    esp_err_t ret = esp_vision_camera_get_framesize_dimensions(framesize, &width, &height);
    if (ret != ESP_OK) {
        return ret;
    }

    if ((width != esp_vision_camera_get_width()) || (height != esp_vision_camera_get_height())) {
        esp_vision_camera_invalidate_observed_frame();
    }

    if (s_camera.initialized) {
        ret = esp_vision_uvc_open_and_start(width, height);
        if (ret != ESP_OK) {
            return ret;
        }
    } else {
        esp_vision_camera_set_dimensions(width, height, width, height);
    }

    return ESP_OK;
}

uint32_t esp_vision_camera_get_width(void)
{
    return s_camera.width;
}

uint32_t esp_vision_camera_get_height(void)
{
    return s_camera.height;
}

esp_err_t esp_vision_camera_set_hmirror(bool enable)
{
    if (!esp_vision_camera_is_vm_task()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (enable != s_camera.hmirror) {
        esp_vision_camera_invalidate_observed_frame();
    }
    s_camera.hmirror = enable;
    return ESP_OK;
}

bool esp_vision_camera_get_hmirror(void)
{
    return s_camera.hmirror;
}

esp_err_t esp_vision_camera_set_vflip(bool enable)
{
    if (!esp_vision_camera_is_vm_task()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (enable != s_camera.vflip) {
        esp_vision_camera_invalidate_observed_frame();
    }
    s_camera.vflip = enable;
    return ESP_OK;
}

bool esp_vision_camera_get_vflip(void)
{
    return s_camera.vflip;
}

uint32_t esp_vision_camera_get_sensor_id(void)
{
    return ESP_VISION_CAMERA_SENSOR_ID;
}

size_t esp_vision_camera_frame_size(void)
{
    return esp_vision_camera_output_size(s_camera.width, s_camera.height, s_camera.output_pixfmt);
}

esp_err_t esp_vision_camera_capture_into(uint8_t *pixels, size_t pixels_size)
{
    if (!esp_vision_camera_is_vm_task()) {
        return ESP_ERR_INVALID_STATE;
    }
    if ((pixels == NULL) || !esp_vision_camera_is_ready()) {
        return ESP_ERR_INVALID_STATE;
    }

    size_t expected_size = esp_vision_camera_frame_size();
    if ((expected_size == 0) || (pixels_size < expected_size)) {
        return ESP_ERR_INVALID_SIZE;
    }

    // The binary semaphore signals a publication or disconnect. Only a new
    // sequence number identifies a frame. Share one deadline across wakeups
    // and bad MJPEG frames so neither can extend a snapshot indefinitely.
    const TickType_t start = xTaskGetTickCount();
    const TickType_t timeout = pdMS_TO_TICKS(ESP_VISION_CAMERA_UVC_FRAME_TIMEOUT_MS);
    esp_err_t ret = ESP_ERR_TIMEOUT;
    for (;;) {
        TickType_t elapsed = xTaskGetTickCount() - start;
        if (elapsed >= timeout || xSemaphoreTake(s_uvc.frame_sem, timeout - elapsed) != pdTRUE) {
            return s_uvc.device_present ? ret : ESP_ERR_NOT_FOUND;
        }
        if (!s_uvc.device_present) {
            return ESP_ERR_NOT_FOUND;
        }

        xSemaphoreTake(s_uvc.jpeg_lock, portMAX_DELAY);
        if (!s_uvc.jpeg_len || s_uvc.jpeg_seq == s_uvc.consumed_seq) {
            xSemaphoreGive(s_uvc.jpeg_lock);
            continue;
        }
        s_uvc.consumed_seq = s_uvc.jpeg_seq;
        ret = ESP_ERR_INVALID_RESPONSE;
        const uint8_t *jpeg_ptr = NULL;
        size_t jpeg_size = 0;
        if (esp_vision_uvc_extract_jpeg_slice(s_uvc.jpeg_buf, s_uvc.jpeg_len, &jpeg_ptr, &jpeg_size)) {
            esp_vision_libs_bytes_view_t src = {
                .data = jpeg_ptr,
                .size_bytes = jpeg_size,
            };
            esp_vision_libs_image_buffer_t dst = {
                .data = pixels,
                .capacity_bytes = expected_size,
                .width = s_camera.width,
                .height = s_camera.height,
                .stride_bytes = expected_size / s_camera.height,
                .format = s_camera.output_pixfmt,
            };
            ret = esp_vision_jpeg_decode(src, &dst);
        }
        xSemaphoreGive(s_uvc.jpeg_lock);

        if (ret == ESP_OK) {
            esp_vision_apply_flip_mirror(pixels,
                                         s_camera.width,
                                         s_camera.height,
                                         s_camera.output_pixfmt,
                                         s_camera.hmirror,
                                         s_camera.vflip);
            return ESP_OK;
        }
        if (ret != ESP_ERR_INVALID_RESPONSE) {
            return ret;
        }
    }
}

esp_err_t esp_vision_camera_get_status(esp_vision_camera_status_t *status)
{
    if (status == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    status->ready = esp_vision_camera_is_ready();
    status->sensor_id = ESP_VISION_CAMERA_SENSOR_ID;
    status->raw_input_width = s_camera.raw_input_width;
    status->raw_input_height = s_camera.raw_input_height;
    status->active_input_width = s_camera.active_input_width;
    status->active_input_height = s_camera.active_input_height;
    status->active_input_offset_x = s_camera.active_input_offset_x;
    status->active_input_offset_y = s_camera.active_input_offset_y;
    status->width = s_camera.width;
    status->height = s_camera.height;
    status->pixfmt = s_camera.output_pixfmt;
    status->hmirror = s_camera.hmirror;
    status->vflip = s_camera.vflip;
    return ESP_OK;
}
