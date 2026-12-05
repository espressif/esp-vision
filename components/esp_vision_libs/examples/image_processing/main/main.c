/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs/image/filter.h"
#include <stdio.h>
#include <string.h>

void app_main(void)
{
    const uint8_t input[] = {0, 32, 64, 96, 128, 160, 192, 255};
    const uint8_t expected[] = {255, 223, 191, 159, 127, 95, 63, 0};
    uint8_t output[sizeof(input)] = {0};
    const esp_vision_libs_image_view_t source = {
        input, sizeof(input), 4, 2, 4, ESP_VISION_LIBS_GRAY8
    };
    esp_vision_libs_image_buffer_t destination = {
        output, sizeof(output), 4, 2, 4, ESP_VISION_LIBS_GRAY8
    };
    const esp_vision_libs_context_config_t configuration = {
        .workspace_internal_bytes = 4096,
        .persistent_internal_limit = 8192,
        .total_peak_internal_limit = 16384,
    };
    const esp_vision_libs_mask_config_t options = {0};
    esp_vision_libs_context_t context = NULL;
    esp_vision_libs_status_t status = esp_vision_libs_context_create(&configuration, &context);
    if (status != ESP_VISION_LIBS_OK) {
        printf("ESP_VISION_LIBS_IMAGE_PROCESSING FAIL create=%d\n", (int)status);
        return;
    }
    status = esp_vision_libs_image_invert(context, &source, NULL, &options, &destination);
    const bool correct = status == ESP_VISION_LIBS_OK && memcmp(output, expected, sizeof(output)) == 0;
    const esp_vision_libs_status_t cleanup = esp_vision_libs_context_destroy(&context);
    printf("ESP_VISION_LIBS_IMAGE_PROCESSING %s operation=%d cleanup=%d\n",
           correct && cleanup == ESP_VISION_LIBS_OK ? "PASS" : "FAIL", (int)status, (int)cleanup);
}
