/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "conversion_pie.h"
#include "image_backend.h"

extern evl_pie_conversion_blocks_fn evl_pie_gray8_to_rgb565_blocks;
extern evl_pie_conversion_blocks_fn evl_pie_rgb565_to_gray8_blocks;
extern evl_pie_conversion_blocks_fn evl_pie_yuv422_to_gray8_blocks;
extern evl_pie_conversion_blocks_fn evl_pie_yuyv422_to_rgb565_blocks;
extern evl_pie_conversion_blocks_fn evl_pie_yvyu422_to_rgb565_blocks;

evl_pie_conversion_blocks_fn *evl_pie_conversion_for(
    esp_vision_libs_pixel_format_t source, esp_vision_libs_pixel_format_t destination, uint32_t left)
{
    evl_pie_conversion_blocks_fn *blocks = NULL;
    if (source == ESP_VISION_LIBS_GRAY8 && destination == ESP_VISION_LIBS_RGB565_LE) {
        blocks = evl_pie_gray8_to_rgb565_blocks;
    } else if (source == ESP_VISION_LIBS_RGB565_LE && destination == ESP_VISION_LIBS_GRAY8) {
        blocks = evl_pie_rgb565_to_gray8_blocks;
    } else if (source == ESP_VISION_LIBS_YUYV422 || source == ESP_VISION_LIBS_YVYU422) {
        if (destination == ESP_VISION_LIBS_GRAY8) {
            blocks = evl_pie_yuv422_to_gray8_blocks;
        } else if (destination == ESP_VISION_LIBS_RGB565_LE && !(left & 1)) {
            blocks = source == ESP_VISION_LIBS_YUYV422 ? evl_pie_yuyv422_to_rgb565_blocks :
                     evl_pie_yvyu422_to_rgb565_blocks;
        }
    }
    return blocks && evl_pie_task_allowed() ? blocks : NULL;
}
