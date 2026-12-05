/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "png_preflight.h"
#include <string.h>

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static uint32_t crc32_bytes(const uint8_t *p, size_t n)
{
    uint32_t crc = UINT32_MAX;
    while (n--) {
        crc ^= *p++;
        for (unsigned i = 0; i < 8; ++i) {
            crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & (0U - (crc & 1U)));
        }
    }
    return crc ^ UINT32_MAX;
}
static bool depth_valid(uint8_t type, uint8_t depth)
{
    switch (type) {
    case 0:
        return depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16;
    case 2:
    case 4:
    case 6:
        return depth == 8 || depth == 16;
    case 3:
        return depth == 1 || depth == 2 || depth == 4 || depth == 8;
    default:
        return false;
    }
}
esp_vision_libs_status_t evl_png_preflight(esp_vision_libs_bytes_view_t encoded, uint32_t *width, uint32_t *height)
{
    const uint8_t *p = encoded.data;
    size_t n = encoded.size_bytes;
    if (!p || !width || !height) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (n >= 2 && ((p[0] == 0xff && p[1] == 0xd8) || (p[0] == 'B' && p[1] == 'M') ||
                   (p[0] == 'P' && (p[1] == '2' || p[1] == '3' || p[1] == '5' || p[1] == '6')))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    static const uint8_t signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (n < 33 || memcmp(p, signature, sizeof(signature)) || be32(p + 8) != 13 ||
            memcmp(p + 12, "IHDR", 4) || crc32_bytes(p + 12, 17) != be32(p + 29)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    uint32_t w = be32(p + 16), h = be32(p + 20);
    if (!w || !h || w > INT32_MAX || h > INT32_MAX || !depth_valid(p[25], p[24]) ||
            p[26] || p[27] || p[28] > 1) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (w > 32767 || h > 32767) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    *width = w;
    *height = h;
    return ESP_VISION_LIBS_OK;
}
