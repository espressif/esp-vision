/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs/image/codec.h"
#include "evl_resource.h"
#include "evl_imlib_scope.h"
#include "host_port.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv)
{
    if (argc != 2) {
        return 2;
    }
    FILE *file = fopen(argv[1], "rb");
    if (!file || fseek(file, 0, SEEK_END)) {
        return 3;
    }
    long length = ftell(file);
    if (length < 33 || fseek(file, 0, SEEK_SET)) {
        return 4;
    }
    uint8_t *data = malloc((size_t)length);
    if (!data || fread(data, 1, (size_t)length, file) != (size_t)length || fclose(file)) {
        return 5;
    }
    esp_vision_libs_context_config_t cfg = {0};
    cfg.persistent_internal_limit = cfg.total_peak_internal_limit = 1024 * 1024;
    cfg.persistent_psram_limit = cfg.total_peak_psram_limit = 1024 * 1024;
    esp_vision_libs_context_t context = NULL;
    assert(esp_vision_libs_context_create(&cfg, &context) == ESP_VISION_LIBS_OK);
    esp_vision_libs_bytes_view_t input = {data, (size_t)length};
    esp_vision_libs_encoded_info_t info;
    size_t workspace = SIZE_MAX;
    assert(esp_vision_libs_image_probe(input, &info) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_image_decode_workspace(&info, ESP_VISION_LIBS_RGB565_LE, &workspace) == ESP_VISION_LIBS_OK);
    assert(workspace == 0);
    esp_vision_libs_decode_config_t config = {.codec = ESP_VISION_LIBS_CODEC_PNG};
    uint8_t pixels[13 * 11 * 2];
    memset(pixels, 0xa5, sizeof(pixels));
    esp_vision_libs_image_buffer_t dst = {pixels, sizeof(pixels), 13, 11, 26, ESP_VISION_LIBS_RGB565_LE};
    assert(esp_vision_libs_image_decode(context, input, &config, &dst) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    config.png_background_set = true;
    config.png_background = (esp_vision_libs_color_t) {
        17, 83, 211
    };
    esp_vision_libs_capabilities_t caps = {0};
    assert(esp_vision_libs_get_capabilities(&caps) == ESP_VISION_LIBS_OK);
    assert((caps.codec_decode_mask & 2) && !(caps.codec_encode_mask & 2));
    dst.format = ESP_VISION_LIBS_GRAY1;
    assert(esp_vision_libs_image_decode(context, input, &config, &dst) == ESP_VISION_LIBS_UNSUPPORTED);
    dst.format = ESP_VISION_LIBS_RGB565_LE;
    dst.data = NULL;
    dst.capacity_bytes = 0;
    data[32] ^= 1;
    size_t calls = test_port_calls();
    assert(esp_vision_libs_image_decode(context, input, &config, &dst) == ESP_VISION_LIBS_BACKEND_ERROR);
    data[32] ^= 1;
    assert(esp_vision_libs_image_decode(context, input, &config, &dst) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    assert(test_port_calls() == calls);
    dst.data = pixels;
    dst.capacity_bytes = sizeof(pixels);
    dst.width = 12;
    assert(esp_vision_libs_image_decode(context, input, &config, &dst) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    dst.width = 13;
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_image_decode(context, input, &config, &dst) == ESP_VISION_LIBS_BUSY);
    evl_context_leave(context);
    assert(evl_imlib_try_lock());
    assert(esp_vision_libs_image_decode(context, input, &config, &dst) == ESP_VISION_LIBS_OK);
    evl_imlib_unlock();
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK && !test_port_blocks());
    fwrite(pixels, 1, sizeof(pixels), stdout);
    free(data);
    return 0;
}
