/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ESP_VISION_BOARD_CONFIG_H
#define ESP_VISION_BOARD_CONFIG_H

#define ESP_VISION_BOARD_ARCH                       "ESP32S3"
#define ESP_VISION_BOARD_TYPE                       "ESP32_S3_DEVKITC_UVC"
#define ESP_VISION_PORT_ESP32                       (1)

#define ESP_VISION_IMLIB_PROFILER_ENABLE            (0)
#define ESP_VISION_IMLIB_GPU_ENABLE                 (0)
#define ESP_VISION_IMLIB_JPEG_CODEC_ENABLE          (0)

#define ESP_VISION_CACHE_LINE_SIZE                  (32)
#define ESP_VISION_ALLOC_ALIGNMENT                  (ESP_VISION_CACHE_LINE_SIZE)
#define ESP_VISION_DMA_ALIGNMENT                    (ESP_VISION_CACHE_LINE_SIZE)

#define ESP_VISION_JPEG_QUALITY_LOW                 (60)
#define ESP_VISION_JPEG_QUALITY_HIGH                (60)
#define ESP_VISION_JPEG_QUALITY_THRESHOLD           (320 * 240 * 2)

/* USB Host UVC Camera configuration (D- = GPIO19, D+ = GPIO20). */
#define ESP_VISION_CAMERA_SENSOR_ID                 (0x5556) /* 'UV' */
#define ESP_VISION_CAMERA_RAW_INPUT_WIDTH           (320)
#define ESP_VISION_CAMERA_RAW_INPUT_HEIGHT          (240)
#define ESP_VISION_CAMERA_ACTIVE_INPUT_WIDTH        (320)
#define ESP_VISION_CAMERA_ACTIVE_INPUT_HEIGHT       (240)
#define ESP_VISION_CAMERA_OUTPUT_QQVGA_WIDTH        (160)
#define ESP_VISION_CAMERA_OUTPUT_QQVGA_HEIGHT       (120)
#define ESP_VISION_CAMERA_OUTPUT_QVGA_WIDTH         (320)
#define ESP_VISION_CAMERA_OUTPUT_QVGA_HEIGHT        (240)
#define ESP_VISION_CAMERA_OUTPUT_VGA_WIDTH          (640)
#define ESP_VISION_CAMERA_OUTPUT_VGA_HEIGHT         (480)
#define ESP_VISION_CAMERA_UVC_CONNECT_TIMEOUT_MS    (5000)
#define ESP_VISION_CAMERA_UVC_FRAME_TIMEOUT_MS      (1500)
#define ESP_VISION_CAMERA_UVC_MAX_JPEG_BYTES        (96 * 1024)
#define ESP_VISION_CAMERA_UVC_FRAME_BUFFERS         (2)
#define ESP_VISION_CAMERA_UVC_NUM_URBS              (3)
#define ESP_VISION_CAMERA_UVC_URB_SIZE              (8 * 1024)

/*
 * 2.0" IPS TFT LCD (240x320 ST7789 SPI) configuration.
 * Default pins follow the ESP32-S3-DevKitC-1 left-side header (IO4..IO7, IO15, IO16)
 * aligned with typical 8-pin ST7789 module silkscreen order: GND, VCC, SCL, SDA, RES, DC, CS, BLK.
 * Pixel clock is set to 40 MHz for clean signal integrity over breadboard jumper wires.
 */
#define ESP_VISION_LCD_WIDTH                        (320)
#define ESP_VISION_LCD_HEIGHT                       (240)
#define ESP_VISION_LCD_SPI_HOST                     (SPI3_HOST)
#define ESP_VISION_LCD_PIXEL_CLOCK_HZ               (40 * 1000 * 1000)
#define ESP_VISION_LCD_CMD_BITS                     (8)
#define ESP_VISION_LCD_PARAM_BITS                   (8)
#define ESP_VISION_LCD_BPP                          (16)
#define ESP_VISION_LCD_PIN_CLK                      (4)
#define ESP_VISION_LCD_PIN_MOSI                     (5)
#define ESP_VISION_LCD_PIN_RST                      (6)
#define ESP_VISION_LCD_PIN_DC                       (7)
#define ESP_VISION_LCD_PIN_CS                       (15)
#define ESP_VISION_LCD_PIN_BL                       (16)
#define ESP_VISION_LCD_SPI_MODE                     (0)
#define ESP_VISION_LCD_TRANS_QUEUE_DEPTH            (4)
#define ESP_VISION_LCD_DMA_CHUNK_LINES              (10)
#define ESP_VISION_LCD_INVERT_COLOR                 (1)
#define ESP_VISION_LCD_SWAP_XY                      (1)
#define ESP_VISION_LCD_MIRROR_X                     (0)
#define ESP_VISION_LCD_MIRROR_Y                     (1)
#define ESP_VISION_LCD_BACKLIGHT_CH                 (1)
#define ESP_VISION_LCD_BACKLIGHT_TIMER              (0)
#define ESP_VISION_LCD_BACKLIGHT_PWM_HZ             (5000)
#define ESP_VISION_LCD_BACKLIGHT_OUTPUT_INVERT      (0)

/*
 * EV-MUX v4 physical defaults and background Wi-Fi/TCP policy.
 * Because native USB OTG is in Host mode for the UVC camera, EV-MUX binds to UART0.
 */
#define ESP_VISION_ENABLE_BACKGROUND_NETWORK        (1)
#define ESP_VISION_WIFI_DEFAULT_SSID                ""
#define ESP_VISION_WIFI_DEFAULT_PASSWORD            ""
#define ESP_VISION_TRANSPORT_DEFAULT_SINK           "uart"
#define ESP_VISION_TRANSPORT_FALLBACK_SINK          "uart"
#define ESP_VISION_ENABLE_TCP_TRANSPORT             (1)
#define ESP_VISION_TCP_PORT                         (3232)

#endif /* ESP_VISION_BOARD_CONFIG_H */
