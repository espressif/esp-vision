/*
 * This file is part of the MicroPython project, http://micropython.org/
 *
 * The MIT License (MIT)
 *
 * Copyright (c) 2022 Blake W. Felt & Angus Gratton
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

// ESP-VISION overlay: USB serialization helpers and builtin UVC descriptor
// support on the upstream v1.28.0 baseline.

#ifndef MICROPY_INCLUDED_SHARED_TINYUSB_MP_USBD_H
#define MICROPY_INCLUDED_SHARED_TINYUSB_MP_USBD_H

#include "py/mpconfig.h"

#ifndef MICROPY_WRAP_TUD_SOF_CB
#define MICROPY_WRAP_TUD_SOF_CB(name) name
#endif

#ifndef MICROPY_WRAP_TUD_CDC_RX_CB
#define MICROPY_WRAP_TUD_CDC_RX_CB(name) name
#endif

#ifndef MICROPY_WRAP_TUD_CDC_LINE_STATE_CB
#define MICROPY_WRAP_TUD_CDC_LINE_STATE_CB(name) name
#endif

#ifndef MICROPY_WRAP_TUD_EVENT_HOOK_CB
#define MICROPY_WRAP_TUD_EVENT_HOOK_CB(name) name
#endif

#ifndef MICROPY_HW_TINYUSB_LL_INIT
#define MICROPY_HW_TINYUSB_LL_INIT()
#endif

#if MICROPY_HW_ENABLE_USBDEV

#include "py/obj.h"
#include "py/objarray.h"
#include "py/runtime.h"

#ifndef NO_QSTR
#include "tusb.h"
#include "device/dcd.h"
#include "class/cdc/cdc_device.h"
#endif

// Keep the built-in configuration length shared by the descriptor definition
// and machine.USBDevice.BUILTIN_DEFAULT. This mirrors the upstream MicroPython
// interface while accounting for the optional UVC descriptor block.
#if MICROPY_HW_ENABLE_USBDEV
#ifndef MICROPY_HW_USB_UVC_FALLBACK_WIDTH
#define MICROPY_HW_USB_UVC_FALLBACK_WIDTH (320)
#endif
#ifndef MICROPY_HW_USB_UVC_FALLBACK_HEIGHT
#define MICROPY_HW_USB_UVC_FALLBACK_HEIGHT (240)
#endif
#define MP_USBD_UVC_FALLBACK_MODE_LIST(X) \
    X(1, MICROPY_HW_USB_UVC_FALLBACK_WIDTH, MICROPY_HW_USB_UVC_FALLBACK_HEIGHT, 49152, 1, 1000000, 0, 0)

#if CFG_TUD_VIDEO
#ifndef MICROPY_HW_USB_UVC_ENABLE_TARGET_MODES
#define MICROPY_HW_USB_UVC_ENABLE_TARGET_MODES (0)
#endif
#ifndef MICROPY_HW_USB_UVC_MODE_TABLE_CAPABLE
#define MICROPY_HW_USB_UVC_MODE_TABLE_CAPABLE (0)
#endif

#if MICROPY_HW_USB_UVC_ENABLE_TARGET_MODES && !MICROPY_HW_USB_UVC_MODE_TABLE_CAPABLE
#error "UVC target modes require a platform commit callback that supports the configured mode table"
#endif

#if MICROPY_HW_USB_UVC_ENABLE_TARGET_MODES && defined(MICROPY_HW_USB_UVC_TARGET_MODE_LIST)
#define MP_USBD_UVC_MODE_LIST(X) MICROPY_HW_USB_UVC_TARGET_MODE_LIST(X)
#else
#define MP_USBD_UVC_MODE_LIST(X) MP_USBD_UVC_FALLBACK_MODE_LIST(X)
#endif

#define MP_USBD_UVC_FRAME_DESC_LEN_1 (TUD_VIDEO_DESC_CS_VS_FRM_MJPEG_DISC_LEN + 4)
#define MP_USBD_UVC_FRAME_DESC_LEN_2 (TUD_VIDEO_DESC_CS_VS_FRM_MJPEG_DISC_LEN + 8)
#define MP_USBD_UVC_FRAME_DESC_LEN_3 (TUD_VIDEO_DESC_CS_VS_FRM_MJPEG_DISC_LEN + 12)
#define MP_USBD_UVC_FRAME_DESC_LEN_SELECT(count) MP_USBD_UVC_FRAME_DESC_LEN_##count
#define MP_USBD_UVC_FRAME_DESC_LEN(count) MP_USBD_UVC_FRAME_DESC_LEN_SELECT(count)
#define MP_USBD_UVC_COUNT_FRAME(index, width, height, max_frame_size, interval_count, interval0, interval1, interval2) + 1
#define MP_USBD_UVC_COUNT (0 MP_USBD_UVC_MODE_LIST(MP_USBD_UVC_COUNT_FRAME))
#define MP_USBD_UVC_FRAME_BYTES(index, width, height, max_frame_size, interval_count, interval0, interval1, interval2) \
    + MP_USBD_UVC_FRAME_DESC_LEN(interval_count)
#define MP_USBD_UVC_DESC_FRAME_BYTES (0 MP_USBD_UVC_MODE_LIST(MP_USBD_UVC_FRAME_BYTES))
#define MP_USBD_UVC_DESC_LEN (TUD_VIDEO_DESC_IAD_LEN + TUD_VIDEO_DESC_STD_VC_LEN + \
    TUD_VIDEO_DESC_CS_VC_LEN + 1 + TUD_VIDEO_DESC_CAMERA_TERM_LEN + \
    TUD_VIDEO_DESC_OUTPUT_TERM_LEN + TUD_VIDEO_DESC_STD_VS_LEN + \
    TUD_VIDEO_DESC_CS_VS_IN_LEN + 1 + TUD_VIDEO_DESC_CS_VS_FMT_MJPEG_LEN + \
    MP_USBD_UVC_DESC_FRAME_BYTES + TUD_VIDEO_DESC_CS_VS_COLOR_MATCHING_LEN + \
    TUD_VIDEO_DESC_STD_VS_LEN + 7)
#else
#define MP_USBD_UVC_MODE_LIST(X)
#define MP_USBD_UVC_COUNT (0)
#define MP_USBD_UVC_DESC_FRAME_BYTES (0)
#define MP_USBD_UVC_DESC_LEN (0)
#endif

#define MP_USBD_BUILTIN_DESC_CFG_LEN (TUD_CONFIG_DESC_LEN + \
    (CFG_TUD_CDC ? TUD_CDC_DESC_LEN : 0) + \
    (CFG_TUD_MSC ? TUD_MSC_DESC_LEN : 0) + \
    (CFG_TUD_VIDEO ? MP_USBD_UVC_DESC_LEN : 0))
#endif // MICROPY_HW_ENABLE_USBDEV

// Initialise TinyUSB device.
static inline void mp_usbd_init_tud(void) {
    tusb_init();
    #if MICROPY_HW_USB_CDC
    tud_cdc_configure_t cfg = {
        .rx_persistent = 0,
        .tx_persistent = 1,
        .tx_overwritabe_if_not_connected = 1,
    };
    tud_cdc_configure(&cfg);
    #endif
}

// Serialize tud_task execution across tasks (recursive mutex, see mp_usbd.c).
// Initialize it on the main task before TinyUSB or the EV transport starts.
void mp_usbd_lock_init(void);
void mp_usbd_lock(void);
void mp_usbd_unlock(void);

#if MICROPY_HW_USB_CDC
// EV-MUX CDC state helpers. The state/read operations serialize with TinyUSB
// callbacks and use USB configuration state, independent of the host's DTR bit.
void mp_usbd_cdc_transport_endpoint_state(bool *present,
                                          bool *mounted,
                                          bool *ready);
void mp_usbd_cdc_transport_rx_state(bool filter_generation,
                                    bool *mounted,
                                    uint32_t *generation,
                                    bool *generation_valid);
size_t mp_usbd_cdc_transport_rx_read(uint32_t expected_generation,
                                     void *buffer,
                                     size_t capacity);
bool mp_usbd_cdc_transport_rx_restart(uint32_t *generation_out);
void mp_usbd_cdc_transport_clear_rx_if_unmounted(void);
#endif

// Run the TinyUSB device task
void mp_usbd_task(void);

#if CFG_TUD_VIDEO
// Only the persistent built-in video worker may wait here, outside the USB lock.
void mp_usbd_wait_for_transfer(uint32_t timeout_ms);
#endif

// Schedule a call to mp_usbd_task(), even if no USB interrupt has occurred
void mp_usbd_schedule_task(void);

// Function to be implemented in port code.
// Can write a string up to MICROPY_HW_USB_DESC_STR_MAX characters long, plus terminating byte.
extern void mp_usbd_port_get_serial_number(char *buf);

// Most ports need to write a hexadecimal serial number from a byte array. This
// is a helper function for this. out_str must be long enough to hold a string of total
// length (2 * bytes_len + 1) (including NUL terminator).
void mp_usbd_hex_str(char *out_str, const uint8_t *bytes, size_t bytes_len);

#if MICROPY_HW_ENABLE_USBDEV
// UVC frame modes are grouped by unique resolution. frame_index is the UVC
// descriptor's 1-based bFrameIndex; interval_100ns must exactly match one of
// that frame's discrete advertised intervals.
typedef struct {
    uint16_t width;
    uint16_t height;
    uint32_t interval_100ns;
    uint32_t max_frame_size;
} mp_usbd_uvc_mode_t;

bool mp_usbd_uvc_default_mode(mp_usbd_uvc_mode_t *mode_out);
bool mp_usbd_uvc_mode_get(uint8_t frame_index, uint32_t interval_100ns,
                          mp_usbd_uvc_mode_t *mode_out);
#endif

const uint8_t *mp_usbd_builtin_configuration(bool other_speed);

// Built-in USB device and configuration descriptor values
extern const tusb_desc_device_t mp_usbd_builtin_desc_dev;
extern const uint8_t mp_usbd_builtin_desc_cfg[];

void mp_usbd_task_callback(mp_sched_node_t *node);

#if !MICROPY_HW_ENABLE_USB_RUNTIME_DEVICE

static inline void mp_usbd_init(void) {
    // Without runtime USB support, this can be a thin wrapper wrapper around tusb_init()
    // which is called in the below helper function.
    mp_usbd_lock_init();
    MICROPY_HW_TINYUSB_LL_INIT();
    mp_usbd_init_tud();
}

static inline void mp_usbd_deinit(void) {
    // Called in soft reset path. No-op if no runtime USB devices require cleanup.
}

#else
// Runtime USB Device support requires more complex init/deinit
void mp_usbd_init(void);
void mp_usbd_deinit(void);

const char *mp_usbd_runtime_string_cb(uint8_t index);

// Maximum number of pending exceptions per single TinyUSB task execution
#define MP_USBD_MAX_PEND_EXCS 2

typedef struct {
    mp_obj_base_t base;

    mp_obj_t desc_dev; // Device descriptor bytes
    mp_obj_t desc_cfg; // Configuration descriptor bytes
    mp_obj_t desc_strs; // List/dict/similar to look up string descriptors by index

    // Runtime device driver callback functions
    mp_obj_t open_itf_cb;
    mp_obj_t reset_cb;
    mp_obj_t control_xfer_cb;
    mp_obj_t xfer_cb;

    mp_obj_t builtin_driver; // Points to one of mp_type_usb_device_builtin_nnn

    bool active; // Has the user set the USB device active?
    bool trigger; // Has the user requested the active state change (or re-activate)?

    // Temporary pointers for xfer data in progress on each endpoint
    // Ensures they aren't garbage collected until the xfer completes
    mp_obj_t xfer_data[CFG_TUD_ENDPPOINT_MAX][2];

    // Pointer to a memoryview that is reused to refer to various pieces of
    // control transfer data that are pushed to USB control transfer
    // callbacks. Python code can't rely on the memoryview contents
    // to remain valid after the callback returns!
    mp_obj_array_t *control_data;

    // Pointers to exceptions thrown inside Python callbacks. See
    // usbd_callback_function_n().
    mp_uint_t num_pend_excs;
    mp_obj_t pend_excs[MP_USBD_MAX_PEND_EXCS];
} mp_obj_usb_device_t;

// Built-in constant objects, possible values of builtin_driver
//
// (Currently not possible to change built-in drivers at runtime, just enable/disable.)
extern const mp_obj_type_t mp_type_usb_device_builtin_default;
extern const mp_obj_type_t mp_type_usb_device_builtin_none;

// Return true if any built-in driver is enabled
static inline bool mp_usb_device_builtin_enabled(const mp_obj_usb_device_t *usbd) {
    return usbd->builtin_driver != MP_OBJ_FROM_PTR(&mp_type_usb_device_builtin_none);
}

#endif // MICROPY_HW_ENABLE_USB_RUNTIME_DEVICE

#endif // MICROPY_HW_ENABLE_USBDEV

#endif // MICROPY_INCLUDED_SHARED_TINYUSB_MP_USBD_H
