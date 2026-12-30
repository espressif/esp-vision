/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "s0_test_control.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdio>
#include <cerrno>
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_mac.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#if CONFIG_IDF_TARGET_ESP32P4 && CONFIG_NATIVE_USB_OTG_CONSOLE
#include "tinyusb_cdc_acm.h"
#include "esp_system.h"
#include "soc/lp_system_reg.h"
#include "soc/soc.h"
#endif

// Use a complete-write stream for measurement records. The default TinyUSB
// console VFS is nonblocking and may return a short write on a full TX FIFO.
#if CONFIG_IDF_TARGET_ESP32P4 && CONFIG_NATIVE_USB_OTG_CONSOLE
static char s0_output_buffer[8192];
static int s0_output_write(void *, const char *data, int size)
{
    int sent = 0;
    const int64_t deadline = esp_timer_get_time() + 2000000;
    for (;;) {
        size_t queued = tinyusb_cdcacm_write_queue(TINYUSB_CDC_ACM_0,
                                                   reinterpret_cast<const uint8_t *>(data + sent), size - sent);
        sent += static_cast<int>(queued);
        // Nonblocking flush avoids the driver's timeout log recursively using
        // this stream. Bound both a full FIFO and a disconnected host.
        const esp_err_t status = tinyusb_cdcacm_write_flush(TINYUSB_CDC_ACM_0, 0);
        if (sent == size && status == ESP_OK) {
            return sent;
        }
        if ((status != ESP_OK && status != ESP_ERR_NOT_FINISHED) || esp_timer_get_time() >= deadline) {
            errno = EIO;
            return -1;
        }
        vTaskDelay(1);
    }
}
#endif

bool s0_test_output_init(void)
{
#if CONFIG_IDF_TARGET_ESP32P4 && CONFIG_NATIVE_USB_OTG_CONSOLE
    FILE *stream = funopen(nullptr, nullptr, s0_output_write, nullptr, nullptr);
    if (!stream) {
        return false;
    }
    if (setvbuf(stream, s0_output_buffer, _IOLBF, sizeof(s0_output_buffer)) != 0) {
        fclose(stream);
        return false;
    }
    stdout = stream;
#endif
    return true;
}

void s0_test_identity(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    esp_chip_info_t chip = {};
    esp_chip_info(&chip);
    uint8_t mac[6] = {};
    const esp_err_t mac_status = esp_efuse_mac_get_default(mac);
    std::printf("S0_IDENTITY {\"device_id\":\"%02x%02x%02x%02x%02x%02x\",\"mac_status\":%d,"
                "\"idf_version\":\"%s\",\"project\":\"%s\",\"chip_revision\":%u,"
                "\"cores\":%u,\"cpu_config_mhz\":%d,\"spiram_heap_bytes\":%zu,\"elf_sha256\":\"",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], mac_status,
                app->idf_ver, app->project_name, chip.revision, chip.cores,
                CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
    for (uint8_t byte : app->app_elf_sha256) {
        std::printf("%02x", byte);
    }
    std::puts("\"}");
}

void s0_test_control_wait(void)
{
#if CONFIG_IDF_TARGET_ESP32P4 && CONFIG_NATIVE_USB_OTG_CONSOLE
    std::puts("S0_CONTROL ready: send b to enter ROM download, r to repeat after reset");
    for (;;) {
        uint8_t command = 0;
        size_t received = 0;
        if (tinyusb_cdcacm_read(TINYUSB_CDC_ACM_0, &command, 1, &received) == ESP_OK && received) {
            if (command == 'b' || command == 'r') {
                std::printf("S0_CONTROL restart=%c\n", command);
                vTaskDelay(pdMS_TO_TICKS(100));
                if (command == 'b') {
                    REG_SET_BIT(LP_SYSTEM_REG_SYS_CTRL_REG, LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT);
                } else {
                    REG_CLR_BIT(LP_SYSTEM_REG_SYS_CTRL_REG, LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT);
                }
                esp_restart();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
#endif
}
