/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "png_decode.h"
#include "evl_resource.h"
#include "host_port.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc != 7) {
        return 2;
    }
    FILE *file = fopen(argv[1], "rb");
    if (!file || fseek(file, 0, SEEK_END)) {
        return 3;
    }
    long length = ftell(file);
    if (length <= 0 || fseek(file, 0, SEEK_SET)) {
        return 4;
    }
    uint8_t *encoded = malloc((size_t)length);
    if (!encoded || fread(encoded, 1, (size_t)length, file) != (size_t)length || fclose(file)) {
        return 5;
    }
    uint32_t width = (uint32_t)strtoul(argv[2], NULL, 10);
    uint32_t height = (uint32_t)strtoul(argv[3], NULL, 10);
    bool gray = atoi(argv[4]) != 0;
    size_t row = (size_t)width * (gray ? 1U : 2U), stride = row + 3;
    size_t size = stride * height;
    uint8_t *allocation = malloc(size + 2);
    if (!allocation) {
        return 6;
    }
    memset(allocation, 0xa5, size + 2);
    esp_vision_libs_image_buffer_t out = {allocation + 1, size, width, height, stride,
                                          gray ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE
                                         };
    esp_vision_libs_context_config_t config = {0};
    config.persistent_internal_limit = config.total_peak_internal_limit = 1024 * 1024;
    config.persistent_psram_limit = config.total_peak_psram_limit = 1024 * 1024;
    int memory_mode = atoi(argv[6]);
    if (memory_mode) {
        config.persistent_psram_limit = config.total_peak_psram_limit = 0;
        config.allow_psram_fallback_to_internal = memory_mode == 1;
    }
    esp_vision_libs_context_t context = NULL;
    if (esp_vision_libs_context_create(&config, &context) != ESP_VISION_LIBS_OK) {
        return 7;
    }
    size_t before = test_port_calls();
    size_t failure = strtoul(argv[5], NULL, 10);
    if (failure) {
        test_port_fail_at(before + failure);
    }
    if (evl_context_enter(context) != ESP_VISION_LIBS_OK) {
        return 8;
    }
    esp_vision_libs_status_t status = evl_png_decode_locked(context,
    (esp_vision_libs_bytes_view_t) {
        encoded, (size_t)length
    }, &out, (esp_vision_libs_color_t) {
        17, 83, 211
    });
    evl_context_leave(context);
    size_t allocations = test_port_calls() - before;
    if (esp_vision_libs_context_destroy(&context) != ESP_VISION_LIBS_OK || test_port_blocks()) {
        return 9;
    }
    if (allocation[0] != 0xa5 || allocation[size + 1] != 0xa5) {
        return 10;
    }
    for (uint32_t y = 0; y < height; ++y) {
        for (size_t i = row; i < stride; ++i) {
            if (allocation[1 + (size_t)y * stride + i] != 0xa5) {
                return 11;
            }
        }
    }
    fprintf(stderr, "%d %zu\n", status, allocations);
    if (status == ESP_VISION_LIBS_OK) {
        for (uint32_t y = 0; y < height; ++y) {
            fwrite(allocation + 1 + (size_t)y * stride, 1, row, stdout);
        }
    }
    free(allocation);
    free(encoded);
    return 0;
}
