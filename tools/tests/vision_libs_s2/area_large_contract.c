/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs_context.h"
#include "esp_vision_libs/image/transform.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/math.h"
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/statistics.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void)
{
    const uint32_t height = 4096;
    const size_t bytes = (size_t)8192 * height;
    uint8_t *pixels = malloc(bytes);
    if (!pixels) {
        return 1;
    }
    memset(pixels, 255, bytes);
    esp_vision_libs_context_config_t config = {
        .workspace_internal_bytes = 96u * 1024u * 1024u,
        .persistent_internal_limit = 128u * 1024u * 1024u,
        .total_peak_internal_limit = 192u * 1024u * 1024u,
    };
    esp_vision_libs_context_t context = NULL;
    if (esp_vision_libs_context_create(&config, &context) != ESP_VISION_LIBS_OK) {
        free(pixels);
        return 1;
    }
    int failed = 0;
    const uint32_t widths[] = {4096, 8192};
    for (size_t i = 0; i < sizeof(widths) / sizeof(widths[0]); ++i) {
        uint32_t width = widths[i];
        esp_vision_libs_image_view_t input = {
            pixels, (size_t)width * height, width, height, width, ESP_VISION_LIBS_GRAY8
        };
        uint8_t guarded[] = {0xa5, 0, 0x5a};
        esp_vision_libs_image_buffer_t output = {guarded + 1, 1, 1, 1, 1, ESP_VISION_LIBS_GRAY8};
        esp_vision_libs_transform_config_t transform = {
            .x_scale = 1.0f / width,
            .y_scale = 1.0f / height,
            .interpolation = ESP_VISION_LIBS_AREA,
            .rgb_channel = -1,
            .alpha = 255,
            .black_background = true,
        };
        esp_vision_libs_status_t status = esp_vision_libs_image_transform(context, &input, NULL, &transform, &output);
        if (status != ESP_VISION_LIBS_OK || guarded[0] != 0xa5 || guarded[1] != 255 || guarded[2] != 0x5a) {
            printf("AREA_FAIL width=%u status=%d value=%u\n", width, status, guarded[1]);
            failed = 1;
        }
    }
    const uint32_t fractional_width = 8191, fractional_height = 8192;
    size_t fractional_bytes = (size_t)fractional_width * fractional_height;
    uint8_t *fractional = realloc(pixels, fractional_bytes);
    if (!fractional) {
        failed = 1;
    } else {
        pixels = fractional;
        memset(pixels, 255, fractional_bytes);
        const esp_vision_libs_image_view_t input = {
            pixels, fractional_bytes, fractional_width, fractional_height, fractional_width, ESP_VISION_LIBS_GRAY8
        };
        uint8_t guarded[] = {0xa5, 0, 0, 0x5a};
        esp_vision_libs_image_buffer_t output = {guarded + 1, 2, 2, 1, 2, ESP_VISION_LIBS_GRAY8};
        const esp_vision_libs_resize_config_t resize = {ESP_VISION_LIBS_AREA};
        esp_vision_libs_status_t status = esp_vision_libs_image_resize(context, &input, NULL, &resize, &output);
        if (status != ESP_VISION_LIBS_OK || guarded[0] != 0xa5 || guarded[1] != 255 ||
                guarded[2] != 255 || guarded[3] != 0x5a) {
            printf("AREA_FRACTIONAL_FAIL status=%d values=%u,%u\n", status, guarded[1], guarded[2]);
            failed = 1;
        }
    }
    if (esp_vision_libs_context_destroy(&context) != ESP_VISION_LIBS_OK) {
        failed = 1;
    }
    free(pixels);
    if (!failed) {
        puts("VISION_LIBS_AREA_LARGE_PASS");
    }
    return failed;
}
