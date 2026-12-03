/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/statistics.h"
#include "host_port.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("BORROW_FAIL line=%d %s\n", __LINE__, #c); return 1; } } while (0)
#define OK(c) CHECK((c) == ESP_VISION_LIBS_OK)
#define W 128
#define H 64
#define ROW (W * 2)
#define PAD 7

static esp_vision_libs_context_config_t limits(size_t size)
{
    esp_vision_libs_context_config_t c = {0};
    c.workspace_internal_bytes = size;
    c.persistent_internal_limit = size + 65536;
    c.total_peak_internal_limit = size + 65536;
    return c;
}
static int run(void)
{
    _Alignas(16) uint8_t packed[ROW * H + 32], padded[(ROW + PAD) * H + 32];
    _Alignas(16) uint8_t mask[W * H], mask_pad[(W + 1) * H + 1];
    uint8_t original[sizeof(packed)], out[ROW * H], ref[ROW * H];
    esp_vision_libs_context_t small = NULL, large = NULL, medium = NULL;
    esp_vision_libs_context_config_t a = limits(2048), b = limits(131072), zero = limits(0);
    esp_vision_libs_context_t direct_ctx = NULL;
    OK(esp_vision_libs_context_create(&a, &small));
    OK(esp_vision_libs_context_create(&b, &large));
    OK(esp_vision_libs_context_create(&zero, &direct_ctx));
    esp_vision_libs_context_config_t middle = limits(22000);
    OK(esp_vision_libs_context_create(&middle, &medium));
    esp_vision_libs_image_buffer_t canvas = {padded + 16, (ROW + PAD) * H, W, H, ROW + PAD, ESP_VISION_LIBS_RGB565_LE};
    size_t reservation;
    OK(esp_vision_libs_draw_rectangle_workspace(&canvas, &reservation));
    esp_vision_libs_context_config_t budget = limits(0);
    budget.workspace_psram_bytes = reservation;
    budget.persistent_psram_limit = reservation + 4096;
    budget.total_peak_psram_limit = budget.persistent_psram_limit;
    esp_vision_libs_context_t sized = NULL;
    OK(esp_vision_libs_context_create(&budget, &sized));
    const size_t blocks = test_port_blocks(), calls = test_port_calls();
    const esp_vision_libs_draw_config_t style[] = {{{255, 0, 0}, 1, false}, {{13, 220, 90}, 4, false}, {{0, 0, 255}, 1, true}};
    const esp_vision_libs_rect_t rect[] = {{4, 5, 37, 27}, {-8, -4, 24, 19}, {120, 57, 30, 30}, {300, 400, 5, 5}};
    for (unsigned variant = 0; variant < 2; ++variant) {
        unsigned offset = variant ? 1 : 0;
        memset(packed, 0x5a, sizeof(packed)); memset(padded, 0x6d, sizeof(padded));
        for (unsigned y = 0; y < H; ++y) for (unsigned x = 0; x < ROW; ++x) {
                packed[16 + y * ROW + x] = padded[16 + offset + y * (ROW + PAD) + x] = (uint8_t)(x * 17 + y * 29);
            }
        esp_vision_libs_image_buffer_t direct = {packed + 16, ROW * H, W, H, ROW, ESP_VISION_LIBS_RGB565_LE};
        esp_vision_libs_image_buffer_t staged = {padded + 16 + offset, (ROW + PAD) * (H - 1) + ROW, W, H, ROW + PAD, ESP_VISION_LIBS_RGB565_LE};
        size_t direct_bytes = SIZE_MAX, staged_bytes = 0;
        OK(esp_vision_libs_draw_rectangle_workspace(&direct, &direct_bytes));
        OK(esp_vision_libs_draw_rectangle_workspace(&staged, &staged_bytes));
        CHECK(direct_bytes == 0 && staged_bytes == reservation && staged_bytes >= ROW * H);
        for (unsigned i = 0; i < sizeof(rect) / sizeof(rect[0]); ++i) for (unsigned j = 0; j < sizeof(style) / sizeof(style[0]); ++j) {
                OK(esp_vision_libs_draw_rectangle(direct_ctx, &direct, &rect[i], &style[j]));
                OK(esp_vision_libs_draw_rectangle(sized, &staged, &rect[i], &style[j]));
                for (unsigned y = 0; y < H; ++y) {
                    CHECK(memcmp(packed + 16 + y * ROW, padded + 16 + offset + y * (ROW + PAD), ROW) == 0);
                    for (unsigned x = 0; x < PAD; ++x) {
                        CHECK(padded[16 + offset + y * (ROW + PAD) + ROW + x] == 0x6d);
                    }
                }
            }
        for (unsigned i = 0; i < 16; ++i) {
            CHECK(packed[i] == 0x5a && packed[sizeof(packed) - 1 - i] == 0x5a);
        }
        memcpy(original, packed, sizeof(packed));
        direct.capacity_bytes--;
        CHECK(esp_vision_libs_draw_rectangle_workspace(&direct, &staged_bytes) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
        CHECK(staged_bytes >= ROW * H);
        CHECK(esp_vision_libs_draw_rectangle(small, &direct, &rect[0], &style[0]) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
        CHECK(memcmp(packed, original, sizeof(packed)) == 0);
        direct.capacity_bytes++;
        CHECK(esp_vision_libs_draw_rectangle_workspace(&direct, (size_t *)direct.data) == ESP_VISION_LIBS_INVALID_ARGUMENT);
        CHECK(esp_vision_libs_draw_rectangle(small, &direct, (const esp_vision_libs_rect_t *)direct.data, &style[0]) == ESP_VISION_LIBS_INVALID_ARGUMENT);
        CHECK(memcmp(packed, original, sizeof(packed)) == 0);
    }
    /* A compact but unaligned canvas must take the staging fallback. */
    memset(packed, 0x5a, sizeof(packed));
    memcpy(original, packed, sizeof(packed));
    esp_vision_libs_image_buffer_t unaligned = {packed + 17, ROW * H, W, H, ROW, ESP_VISION_LIBS_RGB565_LE};
    CHECK(esp_vision_libs_draw_rectangle(small, &unaligned, &rect[0], &style[0]) == ESP_VISION_LIBS_NO_MEMORY);
    CHECK(memcmp(packed, original, sizeof(packed)) == 0);
    OK(esp_vision_libs_draw_rectangle(large, &unaligned, &rect[0], &style[0]));
    CHECK(test_port_blocks() == blocks && test_port_calls() == calls);
    esp_vision_libs_memory_info_t sm, lg;
    OK(esp_vision_libs_context_get_memory_info(small, &sm));
    OK(esp_vision_libs_context_get_memory_info(large, &lg));
    CHECK(sm.workspace_internal_high_water == 0 && lg.workspace_internal_high_water >= ROW * H);
    for (unsigned y = 0; y < H; ++y) {
        memcpy(packed + 16 + y * ROW, padded + 17 + y * (ROW + PAD), ROW);
    }
    for (unsigned y = 0; y < H; ++y) for (unsigned x = 0; x < W; ++x) {
            mask[y * W + x] = mask_pad[1 + y * (W + 1) + x] = (x + y) % 3 ? 255 : 0;
        }
    const esp_vision_libs_image_view_t image = {packed + 16, ROW * H, W, H, ROW, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_image_view_t padded_image = {padded + 17, (ROW + PAD) * (H - 1) + ROW, W, H, ROW + PAD, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_image_view_t m1 = {mask, sizeof(mask), W, H, W, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t m2 = {mask_pad + 1, (W + 1) * (H - 1) + W, W, H, W + 1, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t d1 = {out, sizeof(out), W, H, ROW, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_image_buffer_t d2 = {ref, sizeof(ref), W, H, ROW, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_rect_t roi = {3, 4, 60, 35};
    // Radius two keeps this a test of mask borrowing and the full-image staging fallback.
    esp_vision_libs_filter_config_t f = {.mask = &m1, .radius = 2};
    memcpy(original, packed, sizeof(packed));
    memcpy(out, packed + 16, sizeof(out));
    memcpy(ref, packed + 16, sizeof(ref));
    OK(esp_vision_libs_image_mean(large, &image, &roi, &f, &d1));
    f.mask = &m2;
    OK(esp_vision_libs_image_mean(large, &image, &roi, &f, &d2));
    CHECK(memcmp(out, ref, sizeof(out)) == 0 && memcmp(original, packed, sizeof(packed)) == 0);
    memcpy(ref, packed + 16, sizeof(ref));
    esp_vision_libs_image_view_t inplace = {ref, sizeof(ref), W, H, ROW, ESP_VISION_LIBS_RGB565_LE};
    OK(esp_vision_libs_image_mean(large, &inplace, &roi, &f, &d2));
    CHECK(memcmp(out, ref, sizeof(out)) == 0);
    f.mask = &m1;
    OK(esp_vision_libs_image_mean(medium, &image, &roi, &f, &d1));
    CHECK(memcmp(out, ref, sizeof(out)) == 0);
    f.mask = &m2;
    memset(out, 0xab, sizeof(out));
    CHECK(esp_vision_libs_image_mean(medium, &image, &roi, &f, &d1) == ESP_VISION_LIBS_NO_MEMORY);
    for (unsigned i = 0; i < sizeof(out); ++i) {
        CHECK(out[i] == 0xab);
    }
    f.mask = &m1;
    memcpy(out, packed + 16, sizeof(out));
    OK(esp_vision_libs_image_mean(medium, &image, &roi, &f, &d1));
    CHECK(memcmp(out, ref, sizeof(out)) == 0);
    memset(out, 0xab, sizeof(out));
    CHECK(esp_vision_libs_image_mean(small, &image, &roi, &f, &d1) == ESP_VISION_LIBS_NO_MEMORY);
    for (unsigned i = 0; i < sizeof(out); ++i) {
        CHECK(out[i] == 0xab);
    }
    esp_vision_libs_histogram_config_t hc = {.bin_count = {32, 32, 32}};
    esp_vision_libs_statistics_t s1, s2;
    OK(esp_vision_libs_image_statistics(small, &image, &roi, &hc, &s1));
    OK(esp_vision_libs_image_statistics(large, &padded_image, &roi, &hc, &s2));
    CHECK(memcmp(&s1, &s2, sizeof(s1)) == 0);
    hc.difference = &image;
    OK(esp_vision_libs_image_statistics(small, &image, &roi, &hc, &s1));
    hc.difference = &padded_image;
    OK(esp_vision_libs_image_statistics(large, &padded_image, &roi, &hc, &s2));
    CHECK(memcmp(&s1, &s2, sizeof(s1)) == 0 && memcmp(original, packed, sizeof(packed)) == 0);
    OK(esp_vision_libs_context_get_memory_info(small, &sm));
    CHECK(sm.workspace_internal_high_water < 2048);
    printf("BORROW_WORKSPACE rectangle=0 statistics=%zu staged_at_least=%zu\n", sm.workspace_internal_high_water, (size_t)ROW * H);
    OK(esp_vision_libs_context_destroy(&small)); OK(esp_vision_libs_context_destroy(&large));
    OK(esp_vision_libs_context_destroy(&medium));
    OK(esp_vision_libs_context_destroy(&direct_ctx));
    OK(esp_vision_libs_context_destroy(&sized));
    CHECK(test_port_blocks() == 0);
    return 0;
}
int main(void)
{
    test_port_reset(); CHECK(run() == 0); puts("IMAGE_BORROW_PASS"); return 0;
}
