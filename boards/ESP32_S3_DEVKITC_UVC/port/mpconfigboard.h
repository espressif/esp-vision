#ifndef MICROPY_HW_BOARD_NAME
#define MICROPY_HW_BOARD_NAME "ESP32-S3-DevKitC-1-UVC"
#endif

#ifndef MICROPY_HW_MCU_NAME
#define MICROPY_HW_MCU_NAME "ESP32S3"
#endif

#define MICROPY_HW_USB_MANUFACTURER_STRING "ESP-VISION"
#define MICROPY_HW_USB_PRODUCT_FS_STRING "ESP-VISION " MICROPY_HW_BOARD_NAME

/*
 * Native USB OTG (GPIO19 D-, GPIO20 D+) is dedicated to USB Host UVC camera.
 * Host PC connects exclusively to the onboard UART0 Type-C bridge port.
 */
#define MICROPY_HW_ENABLE_USBDEV (0)
#define MICROPY_HW_USB_CDC (0)
#define MICROPY_HW_USB_MSC (0)
#define MICROPY_HW_ESP_USB_SERIAL_JTAG (0)
#define MICROPY_HW_ENABLE_USB_RUNTIME_DEVICE (0)
#define MICROPY_HW_ENABLE_UART_REPL (1)

// Group adjacent GC tail blocks only with the port's empty loop hook.
#ifndef MICROPY_GC_HOOK_LOOP
#define ESP_VISION_GC_BULK_TAILS (1)
#endif

// Permit a bounded split for repeated small aligned frame copies.
#define ESP_VISION_GC_SMALL_FRAMES (1)

// Allow consecutive frame copies before the first split. Keep the port's
// smaller startup heap when the optional PSRAM initialization fails.
#ifndef MICROPY_GC_INITIAL_HEAP_SIZE
#define MICROPY_GC_INITIAL_HEAP_SIZE (esp_psram_is_initialized() ? 112 * 1024 : 64 * 1024)
#endif

#define MICROPY_PY_ESPNOW (0)
#define MICROPY_HW_ENABLE_SDCARD (0)
#define MICROPY_PY_BLUETOOTH (0)

#ifndef MICROPY_PY_NETWORK_WLAN
#define MICROPY_PY_NETWORK_WLAN (1)
#endif

#define MICROPY_HW_I2C0_SCL (9)
#define MICROPY_HW_I2C0_SDA (8)

#ifndef traceISR_EXIT_TO_SCHEDULER
#define traceISR_EXIT_TO_SCHEDULER()
#endif
