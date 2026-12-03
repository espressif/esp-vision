/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs_types.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    uint8_t pixels[64] = {0};
    esp_vision_libs_image_buffer_t b = {pixels, sizeof(pixels), 3, 2, 10, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_image_view_t v = {NULL, 0, 0, 0, 0, ESP_VISION_LIBS_GRAY1};
    assert(esp_vision_libs_image_buffer_as_view(&b, 16, &v) == ESP_VISION_LIBS_OK);
    assert(v.data == pixels && v.size_bytes == 16 && v.width == 3 && v.height == 2);
    assert(v.stride_bytes == 10 && v.format == ESP_VISION_LIBS_RGB565_LE);
    const esp_vision_libs_image_view_t saved = v;
#define REJECT(buffer, bytes, output) do { \
    assert(esp_vision_libs_image_buffer_as_view((buffer), (bytes), (output)) == ESP_VISION_LIBS_INVALID_ARGUMENT); \
    assert(memcmp(&v, &saved, sizeof(v)) == 0); \
} while (0)
    REJECT(&b, 15, &v);
    REJECT(&b, 65, &v);
    REJECT(NULL, 16, &v);
    REJECT(&b, 16, NULL);
    REJECT(&b, 16, (esp_vision_libs_image_view_t *)(void *)&b);
    REJECT(&b, 16, (esp_vision_libs_image_view_t *)(void *)pixels);
    b.stride_bytes = 5;
    REJECT(&b, 16, &v);
    b.stride_bytes = SIZE_MAX;
    REJECT(&b, 16, &v);
    b.stride_bytes = 10;
    b.width = 32768;
    REJECT(&b, 16, &v);
    b.width = 3;
    b.format = (esp_vision_libs_pixel_format_t)10;
    REJECT(&b, 16, &v);
    b.format = ESP_VISION_LIBS_GRAY1;
    b.width = 33;
    b.stride_bytes = 8;
    assert(esp_vision_libs_image_buffer_as_view(&b, 16, &v) == ESP_VISION_LIBS_OK);
    assert(v.data == pixels && v.format == ESP_VISION_LIBS_GRAY1 && v.size_bytes == 16);
    b.data = pixels + 4;
    b.capacity_bytes = sizeof(pixels) - 4;
    b.width = 3;
    b.stride_bytes = 8;
    b.format = ESP_VISION_LIBS_YUYV422;
    assert(esp_vision_libs_image_buffer_as_view(&b, 14, &v) == ESP_VISION_LIBS_OK);
    assert(v.data == pixels + 4 && v.size_bytes == 14 && v.stride_bytes == 8);
    b.format = ESP_VISION_LIBS_BAYER_BGGR8;
    assert(esp_vision_libs_image_buffer_as_view(&b, 11, &v) == ESP_VISION_LIBS_OK);
    b.data = (void *)(uintptr_t)(UINTPTR_MAX - 1);
    assert(esp_vision_libs_image_buffer_as_view(&b, 16, &v) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    puts("image view contract passed");
    return 0;
}
