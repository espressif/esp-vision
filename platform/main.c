/*
 * This file is part of the MicroPython project, http://micropython.org/
 *
 * Development of the code in this file was sponsored by Microbric Pty Ltd
 *
 * The MIT License (MIT)
 *
 * Copyright (c) 2016 Damien P. George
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

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "esp_event.h"
#include "esp_flash.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_psram.h"
#include "esp_system.h"
#include "device_identity.h"
#include "network_discovery.h"
#include "esp_task.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "extmod/modmachine.h"
#include "mbedtls/platform_time.h"
#include "py/compile.h"
#include "py/cstack.h"
#include "py/gc.h"
#include "py/mphal.h"
#include "py/nlr.h"
#include "py/persistentcode.h"
#include "py/repl.h"
#include "py/runtime.h"
#include "shared/readline/readline.h"
#include "shared/runtime/pyexec.h"
#include "shared/timeutils/timeutils.h"
#include "shared/tinyusb/mp_usbd.h"

#include "modmachine.h"
#if MICROPY_PY_NETWORK
#include "extmod/modnetwork.h"
#include "modnetwork.h"
#endif
#include "modesp32.h"
#include "uart.h"
#include "usb.h"
#include "usb_serial_jtag.h"

#include "camera.h"
#include "debug.h"
#include "display.h"
#include "ev_stdio.h"
#include "ev_control_transport.h"
#include "ev_launcher_state.h"
#include "ev_channel.h"
#include "ev_session.h"
#include "ev_tcp.h"
#include "network_service.h"
#include "fb_alloc.h"
#include "preview.h"
#include "lcd_touch.h"
#include "uvc.h"
#include "py_uvc.h"
#include "storage.h"
#include "usb_auto_download.h"

#if defined(ESP_VISION_ENABLE_IRISFW) && ESP_VISION_ENABLE_IRISFW
#include "irisfw_boot.h"
#endif

#if MICROPY_BLUETOOTH_NIMBLE
#include "extmod/modbluetooth.h"
#endif

#if MICROPY_PY_ESPNOW
#include "modespnow.h"
#endif

#define MP_TASK_PRIORITY (ESP_TASK_PRIO_MIN + 1)

typedef struct _native_code_node_t {
    struct _native_code_node_t *next;
    uint32_t data[];
} native_code_node_t;

static native_code_node_t *native_code_head = NULL;

static void esp_native_code_free_all(void);

int vprintf_null(const char *format, va_list ap)
{
    return 0;
}

#if MICROPY_SSL_MBEDTLS
static time_t platform_mbedtls_time(time_t *timer)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);

    return tv.tv_sec + TIMEUTILS_SECONDS_1970_TO_2000;
}
#endif

void mp_task(void *pvParameter)
{
    volatile uint32_t sp = (uint32_t)esp_cpu_get_sp();
    esp_err_t ev_mux_init_err = ESP_FAIL;

    #if CONFIG_IDF_TARGET_ESP32S31
    ESP_ERROR_CHECK(esp_vision_restart_init());
    #endif
    #if MICROPY_PY_THREAD
    mp_thread_init(pxTaskGetStackStart(NULL), MICROPY_TASK_STACK_SIZE / sizeof(uintptr_t));
    #endif
    #if MICROPY_HW_ESP_USB_SERIAL_JTAG
    usb_serial_jtag_init();
    #endif
    #if MICROPY_HW_ENABLE_USBDEV
    usb_phy_init();
    #endif
    #if MICROPY_HW_USB_CDC_DTR_RTS_BOOTLOADER
    ESP_ERROR_CHECK(esp_vision_usb_auto_download_init());
    #endif
    #if MICROPY_HW_ENABLE_UART_REPL
    uart_stdout_init();
    #endif
    machine_init();

    #if MICROPY_SSL_MBEDTLS
    mbedtls_platform_set_time(platform_mbedtls_time);
    #endif

    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE("esp_init", "can't create event loop: 0x%x\n", err);
    }

    if (!esp_vision_identity_init()) {
        ESP_LOGE("esp_init", "device identity unavailable");
    }
    #if MICROPY_PY_NETWORK
    snprintf(mod_network_hostname_data, MICROPY_PY_NETWORK_HOSTNAME_MAX_LEN + 1, "%s", esp_vision_hostname());
    #endif
    esp_vision_discovery_init();

    // Wi-Fi and its persistent configuration belong to the platform. The
    // worker survives VM resets and starts without waiting for connectivity.
    err = esp_vision_network_start();
    if (err != ESP_OK && err != ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGE("esp_init", "can't start background network: %s", esp_err_to_name(err));
    }

    err = esp_vision_storage_init();
    if (err != ESP_OK) {
        ESP_LOGE("esp_init", "can't initialize storage: %s", esp_err_to_name(err));
    }

    void *mp_task_heap = MP_PLAT_ALLOC_HEAP(MICROPY_GC_INITIAL_HEAP_SIZE);
    if (mp_task_heap == NULL) {
        printf("mp_task_heap allocation failed!\n");
        esp_restart();
    }

    if (ev_transport_init0() != ESP_OK) {
        ESP_LOGE("esp_init", "can't initialize EV-MUX endpoints");
        esp_restart();
    }
    ev_channel_init0();
    if (ev_session_init0() != ESP_OK) {
        ESP_LOGE("esp_init", "can't initialize EV-MUX session manager");
        esp_restart();
    }
    esp_vision_launcher_state_init0();

soft_reset:
    mp_cstack_init_with_top((void *)sp, MICROPY_TASK_STACK_SIZE);
    gc_init(mp_task_heap, mp_task_heap + MICROPY_GC_INITIAL_HEAP_SIZE);
    mp_init();
    #if MICROPY_HW_ENABLE_USBDEV
    // Start the existing EV-MUX CDC stack before camera, filesystem recovery,
    // and boot.py. The transport task below keeps it serviced while the VM is
    // busy; no second USB driver or descriptor owner is involved.
    mp_usbd_init();
    #endif
    ev_mux_init_err = ev_stdio_init0();
    if (ev_mux_init_err == ESP_OK) {
        ev_stdio_start_transport();
        err = ev_tcp_init0();
        if (err != ESP_OK) {
            ESP_LOGE("esp_init", "can't start EV-MUX TCP transport: %s", esp_err_to_name(err));
        }
    } else {
        ESP_LOGE("esp_init",
                 "EV-MUX unavailable for this VM lifetime (%s); raw console remains active; retrying after soft reset",
                 esp_err_to_name(ev_mux_init_err));
    }
    #if MICROPY_HW_ENABLE_USBDEV
    // A media worker failure must leave the existing CDC/control stack running.
    err = esp_vision_uvc_init();
    if (err != ESP_OK) {
        ESP_LOGE("esp_init", "UVC initialization failed: %s (0x%x)",
                 esp_err_to_name(err), (unsigned int)err);
    }
    #endif
    // Probe SD and publish Python storage after the control transports start.
    bool primary_ready = esp_vision_storage_mount_micropython();
    esp_vision_camera_framebuffer_init0();
    esp_vision_camera_init0();
    esp_vision_lcd_touch_deinit();
    esp_vision_display_init0();
    esp_vision_preview_init0();
    esp_vision_debug_printf("[esp-vision] storage status: flash=/flash %s; sdcard=/sdcard %s\n",
                            esp_vision_storage_flash_is_mounted() ? "mounted" : "unavailable",
                            esp_vision_storage_sdcard_is_mounted() ? "mounted" : "unavailable");
    for (unsigned int volume = 0; volume < ESP_VISION_STORAGE_VOLUME_COUNT; ++volume) {
        esp_vision_storage_status_t status;
        esp_vision_storage_get_status((esp_vision_storage_volume_t)volume, &status);
        if (status.supported && status.state != ESP_VISION_STORAGE_READY) {
            esp_vision_debug_printf("[esp-vision] storage %s: %s: %s\n",
                                   volume == ESP_VISION_STORAGE_VOLUME_FLASH ? "flash" : "sd",
                                   esp_vision_storage_status_code(status.state),
                                   esp_vision_storage_status_message(status.state));
        }
    }
    fb_alloc_init0();
    mp_obj_list_append(mp_sys_path, MP_OBJ_NEW_QSTR(MP_QSTR__slash_lib));
    readline_init0();

    machine_pins_init();
    #if MICROPY_PY_MACHINE_I2S
    machine_i2s_init0();
    #endif

    if (ev_mux_init_err == ESP_OK) {
        ev_control_transport_vm_ready();
        #if defined(ESP_VISION_ENABLE_IRISFW) && ESP_VISION_ENABLE_IRISFW
        err = esp_vision_irisfw_confirm_boot();
        if (err != ESP_OK) {
            ESP_LOGE("esp_init", "retained application boot confirmation failed: %s", esp_err_to_name(err));
        }
        #endif
    }

    pyexec_frozen_module("_boot.py", false);
    esp_vision_storage_volume_t primary = esp_vision_storage_root_volume();
    if (primary_ready && esp_vision_storage_python_ready(primary)) {
        if (primary == ESP_VISION_STORAGE_VOLUME_FLASH) {
            pyexec_frozen_module("py_inisetup.py", false);
        }
        int ret = pyexec_file_if_exists("/boot.py");
        if (ret & PYEXEC_FORCED_EXIT) {
            goto soft_reset_exit;
        }
        if (pyexec_mode_kind == PYEXEC_MODE_FRIENDLY_REPL && ret != 0 &&
                esp_vision_storage_root_volume() == primary && esp_vision_storage_python_ready(primary)) {
            esp_vision_launcher_main_entry_begin();
            ret = pyexec_file_if_exists("/main.py");
            esp_vision_launcher_main_entry_end();
            if (ret & PYEXEC_FORCED_EXIT) {
                goto soft_reset_exit;
            }
        }
    } else {
        esp_vision_debug_printf("[esp-vision] primary storage unavailable; startup scripts skipped\n");
    }

    for (;;) {
        if (pyexec_mode_kind == PYEXEC_MODE_RAW_REPL) {
            vprintf_like_t vprintf_log = esp_log_set_vprintf(vprintf_null);
            if (pyexec_raw_repl() != 0) {
                break;
            }
            esp_log_set_vprintf(vprintf_log);
        } else {
            if (pyexec_friendly_repl() != 0) {
                break;
            }
        }
    }

soft_reset_exit:
    // Stop admission before camera/VFS/GC state is destroyed. Background
    // transport and network tasks keep their own buffers and lifetimes.
    ev_stdio_vm_reset_begin();
    esp_vision_lcd_touch_deinit();
    esp_vision_display_deinit();
    py_uvc_soft_reset();
    esp_vision_uvc_reset();
    esp_vision_preview_deinit();
    esp_vision_camera_release_snapshot_buffer();
    esp_vision_camera_deinit();
    fb_alloc_init0();

    #if MICROPY_BLUETOOTH_NIMBLE
    mp_bluetooth_deinit();
    #endif

    #if MICROPY_PY_ESPNOW
    espnow_deinit(mp_const_none);
    MP_STATE_PORT(espnow_singleton) = NULL;
    #endif

    #if MICROPY_PY_MACHINE_UART
    machine_uart_deinit_all();
    #endif
    machine_timer_deinit_all();

    #if MICROPY_PY_ESP32_PCNT
    esp32_pcnt_deinit_all();
    #endif

    #if MICROPY_PY_THREAD
    mp_thread_deinit();
    #endif

    #if MICROPY_HW_ENABLE_USBDEV
    mp_usbd_deinit();
    #endif

    gc_sweep_all();
    #if CONFIG_ESP_VISION_LIBS_ESPDL || CONFIG_ESP_VISION_LIBS_TFLITE
    extern void py_libs_models_reset(void);
    py_libs_models_reset();
    #endif
    esp_native_code_free_all();

    mp_hal_stdout_tx_str("MPY: soft reboot\r\n");

    #if MICROPY_PY_MACHINE_PWM
    machine_pwm_deinit_all();
    #endif
    machine_pins_deinit();
    #if MICROPY_PY_MACHINE_I2C_TARGET
    mp_machine_i2c_target_deinit_all();
    #endif
    machine_deinit();

    #if MICROPY_PY_SOCKET_EVENTS
    socket_events_deinit();
    #endif

    mp_deinit();
    fflush(stdout);

    goto soft_reset;
}

void boardctrl_startup(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        // NVS also holds the storage-writer handoff/quarantine record. Never
        // erase it here to recover a generic NVS initialization error: doing
        // so could silently reopen a volume after an interrupted handoff.
        ESP_LOGE("boardctrl", "NVS unavailable; preserving storage writer state: 0x%x", ret);
    }

    ret = esp_vision_msc_writer_init();
    if (ret != ESP_OK && ret != ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGE("boardctrl", "storage writer gate unavailable; volumes remain fail-closed: 0x%x", ret);
    }

    // esp_flash_t is an opaque type on IDF 6.0, so query the size into a local.
    uint32_t flash_size = 0;
    esp_flash_get_physical_size(NULL, &flash_size);

    if (esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "vfs") == NULL &&
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "ffat") == NULL) {
        size_t offset = 0;
        esp_partition_iterator_t iter = esp_partition_find(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, NULL);
        while (iter != NULL) {
            const esp_partition_t *part = esp_partition_get(iter);
            offset = MAX(offset, part->address + part->size);
            iter = esp_partition_next(iter);
        }

        if (offset > 0 && flash_size > offset) {
            size_t size = flash_size - offset;
            esp_partition_register_external(esp_flash_default_chip,
                                            offset,
                                            size,
                                            "ffat",
                                            ESP_PARTITION_TYPE_DATA,
                                            ESP_PARTITION_SUBTYPE_DATA_FAT,
                                            NULL);
        }
    }
}

void MICROPY_ESP_IDF_ENTRY(void)
{
    MICROPY_BOARD_STARTUP();

    xTaskCreatePinnedToCore(mp_task,
                            "mp_task",
                            MICROPY_TASK_STACK_SIZE / sizeof(StackType_t),
                            NULL,
                            MP_TASK_PRIORITY,
                            &mp_main_task_handle,
                            MP_TASK_COREID);
}

MP_WEAK void nlr_jump_fail(void *val)
{
    printf("NLR jump failed, val=%p\n", val);
    esp_restart();
}

static void esp_native_code_free_all(void)
{
    while (native_code_head != NULL) {
        native_code_node_t *next = native_code_head->next;
        heap_caps_free(native_code_head);
        native_code_head = next;
    }
}

void *esp_native_code_commit(void *buf, size_t len, void *reloc)
{
    len = (len + 3) & ~3;
    size_t len_node = sizeof(native_code_node_t) + len;
    native_code_node_t *node = heap_caps_malloc(len_node, MALLOC_CAP_EXEC);
    #if CONFIG_IDF_TARGET_ESP32S2
    if (node != NULL && !esp_ptr_executable(node)) {
        free(node);
        node = NULL;
    }
    #endif
    if (node == NULL) {
        m_malloc_fail(len_node);
    }
    node->next = native_code_head;
    native_code_head = node;
    void *p = node->data;
    if (reloc) {
        mp_native_relocate(reloc, buf, (uintptr_t)p);
    }
    memcpy(p, buf, len);
    return p;
}
