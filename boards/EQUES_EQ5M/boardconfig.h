/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ESP_VISION_BOARD_CONFIG_H
#define ESP_VISION_BOARD_CONFIG_H

#define ESP_VISION_BOARD_ARCH                  "ESP32P4"
#define ESP_VISION_BOARD_TYPE                  "EQUES_EQ5M"
#define ESP_VISION_PORT_ESP32                       (1)

#define ESP_VISION_IMLIB_PROFILER_ENABLE            (0)
#define ESP_VISION_IMLIB_GPU_ENABLE                 (0)
#define ESP_VISION_IMLIB_JPEG_CODEC_ENABLE          (0)

#define ESP_VISION_CACHE_LINE_SIZE                  (32)
#define ESP_VISION_ALLOC_ALIGNMENT                  (ESP_VISION_CACHE_LINE_SIZE)
#define ESP_VISION_DMA_ALIGNMENT                    (ESP_VISION_CACHE_LINE_SIZE)

// Initial thresholds for optional allocations in the INTERNAL | DMA heap.
#define ESP_VISION_DMA_MIN_FREE                     (8 * 1024)
#define ESP_VISION_DMA_MIN_LARGEST                  (6 * 1024)

#define ESP_VISION_JPEG_QUALITY_LOW                 (60)
#define ESP_VISION_JPEG_QUALITY_HIGH                (60)
#define ESP_VISION_JPEG_QUALITY_THRESHOLD           (320 * 240 * 2)

/* Camera configuration. The 1280x960 window scales by exact powers of two. */
#define ESP_VISION_CAMERA_SENSOR_ID                 (0xcb3a)
#define ESP_VISION_CAMERA_RAW_INPUT_WIDTH           (1920)
#define ESP_VISION_CAMERA_RAW_INPUT_HEIGHT          (1080)
#define ESP_VISION_CAMERA_ACTIVE_INPUT_WIDTH        (1280)
#define ESP_VISION_CAMERA_ACTIVE_INPUT_HEIGHT       (960)
#define ESP_VISION_CAMERA_PPA_OUTPUT_QQVGA_WIDTH    (160)
#define ESP_VISION_CAMERA_PPA_OUTPUT_QQVGA_HEIGHT   (120)
#define ESP_VISION_CAMERA_PPA_OUTPUT_QVGA_WIDTH     (320)
#define ESP_VISION_CAMERA_PPA_OUTPUT_QVGA_HEIGHT    (240)
#define ESP_VISION_CAMERA_PPA_OUTPUT_VGA_WIDTH      (640)
#define ESP_VISION_CAMERA_PPA_OUTPUT_VGA_HEIGHT     (480)
#define ESP_VISION_CAMERA_BUFFER_COUNT              (3)
/* The sensor is mounted rotated by 180 degrees; sensor.reset() restores this orientation. */
#define ESP_VISION_CAMERA_DEFAULT_HMIRROR           (1)
#define ESP_VISION_CAMERA_DEFAULT_VFLIP             (1)
#define ESP_VISION_CAMERA_SCCB_I2C_PORT             (0)
#define ESP_VISION_CAMERA_SCCB_I2C_SCL_PIN          (17)
#define ESP_VISION_CAMERA_SCCB_I2C_SDA_PIN          (16)
#define ESP_VISION_CAMERA_SENSOR_RESET_PIN          (19)
#define ESP_VISION_CAMERA_SENSOR_PWDN_PIN           (-1)
#define ESP_VISION_CAMERA_XCLK_PIN                  (21)
#define ESP_VISION_CAMERA_SCCB_I2C_FREQ             (100000)
#define ESP_VISION_CAMERA_XCLK_FREQ                 (24000000)
#define ESP_VISION_CAMERA_ENABLE_PIN_0              (5)
#define ESP_VISION_CAMERA_ENABLE_PIN_1              (6)
#define ESP_VISION_CAMERA_LDO_CHAN_ID               (4)
#define ESP_VISION_CAMERA_LDO_VOLTAGE_MV            (1800)

/* EV-MUX v4 physical defaults and background Wi-Fi/TCP policy.
 * Native/Hosted WLAN is enabled separately in the port/IDF configuration.
 * This board has no radio, so network services stay off.
 */
#define ESP_VISION_ENABLE_BACKGROUND_NETWORK       (0)
#define ESP_VISION_WIFI_DEFAULT_SSID                ""
#define ESP_VISION_WIFI_DEFAULT_PASSWORD            ""
#define ESP_VISION_TRANSPORT_DEFAULT_SINK          "usb"
#define ESP_VISION_TRANSPORT_FALLBACK_SINK         "usb"
#define ESP_VISION_PREVIEW_CRC32_ENABLE            (0)
#define ESP_VISION_ENABLE_TCP_TRANSPORT            (0)
#define ESP_VISION_TCP_PORT                        (3232)

#endif /* ESP_VISION_BOARD_CONFIG_H */
