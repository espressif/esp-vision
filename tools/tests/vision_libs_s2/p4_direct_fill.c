/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <assert.h>
#include <string.h>
#include "esp_vision_libs/image/draw.h"
#include "evl_imlib_scope.h"
#include "evl_ppa.h"

static esp_vision_libs_status_t response;
static unsigned attempts;

esp_vision_libs_status_t evl_ppa_try_fill(esp_vision_libs_context_t ctx, esp_vision_libs_image_buffer_t *dst,
                                          const esp_vision_libs_rect_t *rect, uint32_t pixel)
{
    assert(evl_context_enter(ctx) == ESP_VISION_LIBS_BUSY);
    assert(pixel == 255);
    ++attempts;
    (void)rect;
    if (response == ESP_VISION_LIBS_BACKEND_ERROR) {
        // A failed cache sync after DMA must not trigger another write.
        ((uint8_t *)dst->data)[0] = 42;
    }
    return response;
}

int main(void)
{
    esp_vision_libs_context_config_t limits = {
        .persistent_internal_limit = 4096,
        .total_peak_internal_limit = 4096
    };
    esp_vision_libs_context_t ctx = NULL;
    assert(esp_vision_libs_context_create(&limits, &ctx) == ESP_VISION_LIBS_OK);
    uint8_t data[48] = {0}, expected[48] = {0};
    esp_vision_libs_image_buffer_t dst = {data + 2, 44, 8, 4, 11, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_rect_t rect = {-1, 2, 6, 5};
    const esp_vision_libs_draw_config_t style = {{255, 255, 255}, 1, true};
    const esp_vision_libs_mask_config_t mask = {0};
    response = ESP_VISION_LIBS_UNSUPPORTED;
    assert(evl_imlib_try_lock());
    assert(esp_vision_libs_draw_rectangle(ctx, &dst, &rect, &style) == ESP_VISION_LIBS_BUSY);
    evl_imlib_unlock();
    assert(attempts == 1 && !memcmp(data, expected, sizeof(data)));
    dst.capacity_bytes = 40;
    assert(esp_vision_libs_draw_rectangle(ctx, &dst, &rect, &style) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    assert(attempts == 1 && !memcmp(data, expected, sizeof(data)));
    dst.capacity_bytes = 44;
    assert(esp_vision_libs_draw_rectangle(ctx, &dst, &rect, &style) == ESP_VISION_LIBS_OK);
    memset(expected + 24, 255, 5);
    memset(expected + 35, 255, 5);
    assert(attempts == 2 && !memcmp(data, expected, sizeof(data)));
    response = ESP_VISION_LIBS_BACKEND_ERROR;
    assert(esp_vision_libs_draw_clear(ctx, &dst, style.color, &mask) == response);
    expected[2] = 42;
    assert(attempts == 3 && !memcmp(data, expected, sizeof(data)));
    response = ESP_VISION_LIBS_UNSUPPORTED;
    assert(esp_vision_libs_draw_clear(ctx, &dst, style.color, &mask) == ESP_VISION_LIBS_OK);
    for (int y = 0; y < 4; ++y) {
        memset(expected + 2 + 11 * y, 255, 8);
    }
    assert(attempts == 4 && !memcmp(data, expected, sizeof(data)));
    assert(esp_vision_libs_context_destroy(&ctx) == ESP_VISION_LIBS_OK);
    return 0;
}
