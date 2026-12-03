/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs/image/transform.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/math.h"
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/statistics.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv)
{
    if (argc != 6) {
        return 2;
    }
    unsigned w = (unsigned)strtoul(argv[1], NULL, 10), h = (unsigned)strtoul(argv[2], NULL, 10);
    unsigned dw = (unsigned)strtoul(argv[3], NULL, 10), dh = (unsigned)strtoul(argv[4], NULL, 10);
    int format = atoi(argv[5]);
    unsigned full_w = w + 2, full_h = h + 2;
    size_t stride = format == 0 ? 4 : (size_t)full_w * (format == 1 ? 1 : 2);
    size_t out_stride = format == 0 ? 4 : (size_t)dw * (format == 1 ? 1 : 2);
    _Alignas(4) uint8_t input[512], output[256] = {0};
    if (stride * full_h > sizeof(input) || out_stride * dh > sizeof(output) ||
            fread(input, 1, stride * full_h, stdin) != stride * full_h) {
        return 3;
    }
    esp_vision_libs_image_view_t view = {input, stride * full_h, full_w, full_h, stride, (esp_vision_libs_pixel_format_t)format};
    esp_vision_libs_image_buffer_t buffer = {output, out_stride * dh, dw, dh, out_stride, (esp_vision_libs_pixel_format_t)format};
    esp_vision_libs_rect_t roi = {1, 1, (int32_t)w, (int32_t)h};
    const esp_vision_libs_resize_config_t config = {ESP_VISION_LIBS_AREA};
    esp_vision_libs_context_config_t limits = {0};
    limits.workspace_internal_bytes = 65536;
    limits.persistent_internal_limit = 131072;
    limits.total_peak_internal_limit = 262144;
    esp_vision_libs_context_t context = NULL;
    if (esp_vision_libs_context_create(&limits, &context) != ESP_VISION_LIBS_OK) {
        return 4;
    }
    int status = esp_vision_libs_image_resize(context, &view, &roi, &config, &buffer);
    if (esp_vision_libs_context_destroy(&context) != ESP_VISION_LIBS_OK) {
        return 5;
    }
    if (status != ESP_VISION_LIBS_OK) {
        fprintf(stderr, "status=%d\n", status);
        return 6;
    }
    fwrite(output, 1, out_stride * dh, stdout);
    return 0;
}
