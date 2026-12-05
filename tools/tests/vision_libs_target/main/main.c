/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { printf("NATIVE_LIBS_DETAIL line=%d expression=%s\n", __LINE__, #condition); return false; } } while (0)
#define OK(operation) CHECK((operation) == ESP_VISION_LIBS_OK)

static const esp_vision_libs_context_config_t image_budget = {
    .workspace_internal_bytes = 8192,
    .persistent_internal_limit = 16384,
    .total_peak_internal_limit = 32768,
};

static unsigned read_rgb565(const uint8_t *p)
{
    return p[0] | ((unsigned)p[1] << 8);
}

static void write_rgb565(uint8_t *p, unsigned value)
{
    p[0] = value;
    p[1] = value >> 8;
}

static bool mean_contract(esp_vision_libs_context_t ctx)
{
    static const uint8_t qvga[120 * 160 * 2];
    const esp_vision_libs_image_view_t dimensions = {
        qvga, sizeof(qvga), 120, 160, 240, ESP_VISION_LIBS_RGB565_LE
    };
    size_t workspace = 0;
    OK(esp_vision_libs_image_rgb565_mean3_workspace(&dimensions, &workspace));
    CHECK(workspace == 480);

    enum { WIDTH = 5, HEIGHT = 4, STRIDE = 13 };
    uint8_t source[2 + HEIGHT * STRIDE], output[sizeof(source)], expected[sizeof(source)];
    memset(source, 0xa5, sizeof(source));
    for (int y = 0; y < HEIGHT; ++y) {
        for (int x = 0; x < WIDTH; ++x) {
            write_rgb565(source + 1 + y * STRIDE + 2 * x, 0x9c17u * x + 0x1bdu * y);
        }
    }
    memcpy(output, source, sizeof(source));
    memcpy(expected, source, sizeof(source));
    const esp_vision_libs_rect_t roi = {1, 1, WIDTH - 2, HEIGHT - 2};
    for (int y = 1; y < HEIGHT - 1; ++y) {
        for (int x = 1; x < WIDTH - 1; ++x) {
            unsigned r = 0, g = 0, b = 0;
            for (int j = -1; j <= 1; ++j) {
                for (int i = -1; i <= 1; ++i) {
                    unsigned v = read_rgb565(source + 1 + (y + j) * STRIDE + 2 * (x + i));
                    r += v >> 11;
                    g += (v >> 5) & 63;
                    b += v & 31;
                }
            }
            const unsigned value = ((r * 7281 / 65536) << 11) | ((g * 7281 / 65536) << 5) | (b * 7281 / 65536);
            write_rgb565(expected + 1 + y * STRIDE + 2 * x, value);
        }
    }
    const esp_vision_libs_image_view_t view = {
        output + 1, HEIGHT * STRIDE, WIDTH, HEIGHT, STRIDE, ESP_VISION_LIBS_RGB565_LE
    };
    esp_vision_libs_image_buffer_t buffer = {
        output + 1, HEIGHT * STRIDE, WIDTH, HEIGHT, STRIDE, ESP_VISION_LIBS_RGB565_LE
    };
    const esp_vision_libs_filter_config_t filter = {.radius = 1};
    esp_vision_libs_image_view_t invalid = view;
    invalid.stride_bytes = WIDTH * 2 - 1;
    CHECK(esp_vision_libs_image_mean(ctx, &invalid, &roi, &filter, &buffer) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(!memcmp(output, source, sizeof(source)));
    OK(esp_vision_libs_image_mean(ctx, &view, &roi, &filter, &buffer));
    CHECK(!memcmp(output, expected, sizeof(output)));
    return true;
}

static bool draw_contract(esp_vision_libs_context_t ctx)
{
    static const uint8_t indices[] = {1, 2, 3, 0, 4, 5, 6, 0};
    uint16_t palette[256] = {[1] = 0xf800, [2] = 0x07e0, [3] = 0x001f, [4] = 0xffff, [5] = 0x780f, [6] = 0xffe0};
    uint8_t output[2 + 3 * 13], expected[sizeof(output)];
    memset(output, 0xa5, sizeof(output));
    memcpy(expected, output, sizeof(output));
    const esp_vision_libs_image_view_t image = {indices, sizeof(indices), 3, 2, 4, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &image};
    const esp_vision_libs_rect_t roi = {1, 0, 2, 2};
    const esp_vision_libs_point_t origin = {2, 1};
    const esp_vision_libs_transform_config_t draw = {
        .x_scale = 1, .y_scale = 1, .rgb_channel = -1, .alpha = 255,
        .color_palette = palette, .color_palette_count = 256,
        .interpolation = ESP_VISION_LIBS_NEAREST, .aspect = ESP_VISION_LIBS_ASPECT_EXPLICIT,
    };
    esp_vision_libs_image_buffer_t canvas = {
        output + 1, sizeof(output) - 2, 5, 3, 13, ESP_VISION_LIBS_RGB565_LE
    };
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            write_rgb565(expected + 1 + (y + origin.y) * 13 + 2 * (x + origin.x), palette[indices[y * 4 + x + 1]]);
        }
    }
    OK(esp_vision_libs_draw_image(ctx, &canvas, &operand, origin, &roi, &draw));
    CHECK(!memcmp(output, expected, sizeof(output)));

    uint8_t grayscale[18];
    const uint16_t rgb[] = {0x0000, 0xffff};
    const esp_vision_libs_image_view_t rgb_view = {rgb, sizeof(rgb), 2, 1, 4, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_operand_t rgb_operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &rgb_view};
    esp_vision_libs_transform_config_t no_palette = draw;
    no_palette.color_palette = NULL;
    no_palette.color_palette_count = 0;
    canvas = (esp_vision_libs_image_buffer_t) {
        grayscale + 1, sizeof(grayscale) - 2, 5, 2, 8, ESP_VISION_LIBS_GRAY8
    };
    memset(grayscale, 0xa5, sizeof(grayscale));
    OK(esp_vision_libs_draw_image(ctx, &canvas, &rgb_operand, origin, NULL, &no_palette));
    for (size_t i = 0; i < sizeof(grayscale); ++i) {
        const uint8_t wanted = i == 11 ? 0 : i == 12 ? 255 : 0xa5;
        CHECK(grayscale[i] == wanted);
    }
    return true;
}

#if ESP_VISION_LIBS_HAS_FEATURES && ESP_VISION_LIBS_HAS_BARCODE && ESP_VISION_LIBS_HAS_PNG_DECODE

#include "qr_fixture.h"

typedef struct {
    esp_vision_libs_qrcode_t items[2];
    uint8_t bytes[26];
    unsigned calls;
    bool fail;
} reservation_t;

static esp_vision_libs_status_t reserve_codes(void *user, size_t item_bytes, size_t align,
                                              size_t payload_bytes, esp_vision_libs_result_storage_t *out)
{
    reservation_t *reservation = user;
    ++reservation->calls;
    if (reservation->fail || item_bytes > sizeof(reservation->items) || payload_bytes > sizeof(reservation->bytes)
            || align != _Alignof(esp_vision_libs_qrcode_t)) {
        return ESP_VISION_LIBS_CALLBACK_ERROR;
    }
    out->items = reservation->items;
    out->items_capacity_bytes = sizeof(reservation->items);
    out->payload = reservation->bytes;
    out->payload_capacity_bytes = sizeof(reservation->bytes);
    return ESP_VISION_LIBS_OK;
}

static bool qr_contract(esp_vision_libs_context_t ctx)
{
    enum { SIDE = 87 };
    static uint8_t pixels[SIDE * SIDE * 2];
    const esp_vision_libs_image_view_t view = {
        pixels, sizeof(pixels), SIDE * 2, SIDE, SIDE * 2, ESP_VISION_LIBS_GRAY8
    };
    const esp_vision_libs_codes_config_t codes = {2, 26};
    reservation_t reservation = {0};
    const esp_vision_libs_result_allocator_t allocator = {reserve_codes, &reservation};
    for (unsigned count = 0; count <= 2; ++count) {
        memset(pixels, 255, sizeof(pixels));
        for (unsigned i = 0; i < count; ++i) {
            for (unsigned y = 0; y < 63; ++y) {
                for (unsigned x = 0; x < 63; ++x) {
                    pixels[(y + 12) * (SIDE * 2) + i * SIDE + x + 12] = qr_modules[y / 3][x / 3] == '1' ? 0 : 255;
                }
            }
        }
        esp_vision_libs_qrcode_buffer_t out = {0};
        esp_vision_libs_bytes_buffer_t payload = {0};
        if (count == 2) {
            reservation.fail = true;
            CHECK(esp_vision_libs_find_qrcodes_with_allocator(ctx, &view, NULL, &codes, &allocator, &out, &payload)
                  == ESP_VISION_LIBS_CALLBACK_ERROR);
            CHECK(!out.items && !out.count && !payload.data && !payload.size_bytes);
            reservation.fail = false;
        }
        reservation.calls = 0;
        OK(esp_vision_libs_find_qrcodes_with_allocator(ctx, &view, NULL, &codes, &allocator, &out, &payload));
        CHECK(out.count == count && payload.size_bytes == count * 13 && reservation.calls == (count != 0));
        unsigned seen = 0;
        for (unsigned i = 0; i < count; ++i) {
            const esp_vision_libs_qrcode_t *item = out.items + i;
            const unsigned symbol = item->box.x >= SIDE;
            CHECK(symbol < count && !(seen & (1u << symbol)));
            seen |= 1u << symbol;
            CHECK(abs(item->box.x - (int)(12 + symbol * SIDE)) <= 2 && abs(item->box.y - 12) <= 2);
            CHECK(abs(item->box.width - 63) <= 2 && abs(item->box.height - 63) <= 2);
            CHECK(item->payload.length == 13 && item->payload.offset <= payload.size_bytes - 13);
            CHECK(!memcmp(payload.data + item->payload.offset, "ESP-VISION S2", 13));
        }
    }
    return true;
}

static bool barcode_contract(esp_vision_libs_context_t ctx)
{
    // EAN-13 for 4006381333931, generated from the digit codewords in barcode_contract.c.
    static const char bars[] = "10100011010100111010111101111010001001011001101010100001010000101000010111010010000101100110101";
    enum { WIDTH = 357, HEIGHT = 48 };
    static uint8_t pixels[WIDTH * HEIGHT];
    memset(pixels, 255, sizeof(pixels));
    for (size_t y = 4; y < HEIGHT - 4; ++y) {
        for (size_t i = 0; i < sizeof(bars) - 1; ++i) {
            memset(pixels + y * WIDTH + (i + 12) * 3, bars[i] == '1' ? 0 : 255, 3);
        }
    }
    const esp_vision_libs_image_view_t view = {
        pixels, sizeof(pixels), WIDTH, HEIGHT, WIDTH, ESP_VISION_LIBS_GRAY8
    };
    const esp_vision_libs_codes_config_t config = {2, 26};
    esp_vision_libs_barcode_t items[2];
    uint8_t bytes[26];
    esp_vision_libs_barcode_buffer_t out = {items, 2, 0, 0};
    esp_vision_libs_bytes_buffer_t payload = {bytes, sizeof(bytes), 0, 0};
    OK(esp_vision_libs_find_barcodes(ctx, &view, NULL, &config, &out, &payload));
    CHECK(out.count == 1 && payload.size_bytes == 13 && !memcmp(bytes, "4006381333931", 13));
    CHECK(items[0].box.x >= 32 && items[0].box.x <= 40 && items[0].box.width >= 280);
    return true;
}

static bool codec_contract(esp_vision_libs_context_t ctx)
{
    const uint8_t jpeg[] = {0xff, 0xd8, 0xff, 0xc0, 0x00, 0x11};
    const uint8_t png[] = {137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    const uint8_t pgm[] = {'P', '5', '\n', '2', ' ', '2', '\n', '2', '5', '5', '\n', 0, 31, 127, 255};
    uint8_t pixels[6];
    memset(pixels, 0xa5, sizeof(pixels));
    esp_vision_libs_image_buffer_t out = {pixels + 1, 4, 2, 2, 2, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_decode_config_t config = {.codec = ESP_VISION_LIBS_CODEC_JPEG, .png_background_set = true};
    CHECK(esp_vision_libs_image_decode(ctx, (esp_vision_libs_bytes_view_t) {
        jpeg, sizeof(jpeg)
    }, &config, &out)
    == ESP_VISION_LIBS_BACKEND_ERROR);
    CHECK(pixels[0] == 0xa5 && pixels[5] == 0xa5);
    config.codec = ESP_VISION_LIBS_CODEC_PNG;
    CHECK(esp_vision_libs_image_decode(ctx, (esp_vision_libs_bytes_view_t) {
        png, sizeof(png)
    }, &config, &out)
    == ESP_VISION_LIBS_BACKEND_ERROR);
    CHECK(pixels[0] == 0xa5 && pixels[5] == 0xa5);
    config.codec = ESP_VISION_LIBS_CODEC_PNM;
    OK(esp_vision_libs_image_decode(ctx, (esp_vision_libs_bytes_view_t) {
        pgm, sizeof(pgm)
    }, &config, &out));
    CHECK(!memcmp(pixels + 1, pgm + sizeof(pgm) - 4, 4) && pixels[0] == 0xa5 && pixels[5] == 0xa5);
    return true;
}

static bool features_contract(void)
{
    const esp_vision_libs_context_config_t budget = {
        .persistent_internal_limit = 64 * 1024,
        .workspace_psram_bytes = 1024 * 1024,
        .persistent_psram_limit = 1152 * 1024,
        .total_peak_internal_limit = 96 * 1024,
        .total_peak_psram_limit = 1280 * 1024,
    };
    esp_vision_libs_context_t ctx = NULL;
    OK(esp_vision_libs_context_create(&budget, &ctx));
    const bool good = qr_contract(ctx) && barcode_contract(ctx) && codec_contract(ctx);
    return esp_vision_libs_context_destroy(&ctx) == ESP_VISION_LIBS_OK && good;
}
#endif

void app_main(void)
{
    esp_vision_libs_context_t ctx = NULL;
    bool image = esp_vision_libs_context_create(&image_budget, &ctx) == ESP_VISION_LIBS_OK;
    if (image) {
        image = mean_contract(ctx) && draw_contract(ctx);
        image = esp_vision_libs_context_destroy(&ctx) == ESP_VISION_LIBS_OK && image;
    }
    printf("NATIVE_LIBS_RESULT L1 %s\n", image ? "PASS" : "FAIL");
#if ESP_VISION_LIBS_HAS_FEATURES && ESP_VISION_LIBS_HAS_BARCODE && ESP_VISION_LIBS_HAS_PNG_DECODE
    printf("NATIVE_LIBS_RESULT L2 %s\n", features_contract() ? "PASS" : "FAIL");
#endif
    puts("NATIVE_LIBS_END");
}
