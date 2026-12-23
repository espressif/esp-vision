/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs/image/transform.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/math.h"
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/statistics.h"
#include "host_port.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("DRAW_BUFFERS_FAIL line=%d %s\n", __LINE__, #c); return 1; } } while (0)
#define OK(c) CHECK((c) == ESP_VISION_LIBS_OK)
#define SW 32
#define SH 24
#define DW 24
#define DH 24
#define GUARD 16
#define CASES 64

/* Fixed byte-level results from the staged public C path at 9a277875.
 * ROI cases 1/15/29/43 incorporate the source-coordinate fix at 94166c6d;
 * image_contract.c independently checks ROI sampling against explicit pixels.
 * The padded reference below additionally checks every pixel, not only hashes. */
static const uint32_t golden[CASES] = {
    0xb2046745u, 0x09f75ec5u, 0xd27d7bcdu, 0x9bee1a05u,
    0x63c2fed1u, 0xa22ad00du, 0x5e13d616u, 0x50e86494u,
    0xfb0f6592u, 0x7c9dae9du, 0x47f180a5u, 0x0597f622u,
    0x8b6dd165u, 0x8b6dd165u, 0x7a592f75u, 0xfcc59cb7u,
    0x67344b86u, 0xf10bcddfu, 0xf1bcd279u, 0x06996e31u,
    0x1b6b8baeu, 0xf47d7950u, 0x73d768dcu, 0xcf9a73a5u,
    0x37d4e933u, 0x97a74d3cu, 0x8b6dd165u, 0x8b6dd165u,
    0xb7d2c711u, 0xda92f848u, 0x53120c7au, 0x53f54820u,
    0x4fd8b5e1u, 0x8ce1f8a5u, 0x7c22eba3u, 0x3536dc17u,
    0x7218db01u, 0x5f3616f3u, 0x2c71a5d3u, 0x4a772217u,
    0x8b6dd165u, 0x8b6dd165u, 0xe23ea20bu, 0x69eb1eddu,
    0xc3b9a007u, 0x7e05c2c9u, 0xc9b1b16fu, 0x623caf43u,
    0x6d4320d5u, 0xeec37838u, 0xe84c8551u, 0x9e45a760u,
    0x31e7e6bdu, 0xb92d588fu, 0x8b6dd165u, 0x8b6dd165u,
    0xb2046745u, 0xe8ce9681u, 0x7a592f75u, 0xe0ba0ee6u,
    0xb7d2c711u, 0x5153940au, 0xe23ea20bu, 0x31bf5212u,
};

static uint32_t hash(const uint8_t *data, size_t size)
{
    uint32_t result = 2166136261u;
    for (size_t i = 0; i < size; ++i) {
        result = (result ^ data[i]) * 16777619u;
    }
    return result;
}

static esp_vision_libs_transform_config_t transform(void)
{
    esp_vision_libs_transform_config_t c = {0};
    c.x_scale = c.y_scale = 0.75f;
    c.rgb_channel = -1;
    c.alpha = 255;
    c.aspect = ESP_VISION_LIBS_ASPECT_EXPLICIT;
    c.black_background = true;
    return c;
}

static esp_vision_libs_context_config_t limits(size_t workspace)
{
    esp_vision_libs_context_config_t config = {0};
    config.workspace_internal_bytes = workspace;
    config.persistent_internal_limit = workspace + 65536;
    config.total_peak_internal_limit = workspace + 65536;
    return config;
}

static int pixels(void)
{
    esp_vision_libs_context_config_t config = limits(65536);
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&config, &context));
    _Alignas(16) uint8_t source[SW * SH * 2 + GUARD * 2];
    _Alignas(16) uint8_t packed[DW * DH * 2 + GUARD * 2];
    _Alignas(16) uint8_t padded[(DW * 2 + 8) * DH + GUARD * 2];
    uint8_t original[sizeof(source)];
    uint8_t mask_data[DW * DH];
    uint16_t palette[256];
    memset(source, 0xa5, sizeof(source));
    for (size_t i = 0; i < SW * SH * 2; ++i) {
        source[GUARD + i] = (uint8_t)((i * 37u + (i / 17u) * 71u) ^ (i >> 3));
    }
    memcpy(original, source, sizeof(source));
    for (unsigned i = 0; i < sizeof(mask_data); ++i) {
        mask_data[i] = i % 3 ? 255 : 0;
    }
    for (unsigned i = 0; i < 256; ++i) {
        palette[i] = (uint16_t)(i * 251u);
    }
    const esp_vision_libs_image_view_t mask = {mask_data, sizeof(mask_data), DW, DH, DW, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t view = {source + GUARD, SW * SH * 2, SW, SH, SW * 2, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &view};
    const esp_vision_libs_rect_t roi = {3, 5, 20, 16};
    for (unsigned i = 0; i < CASES; ++i) {
        memset(packed, 0xa5, sizeof(packed));
        memset(padded, 0xa5, sizeof(padded));
        for (unsigned y = 0; y < DH; ++y) {
            for (unsigned x = 0; x < DW * 2; ++x) {
                packed[GUARD + y * DW * 2 + x] = (uint8_t)(x * 13 + y * 19);
                padded[GUARD + y * (DW * 2 + 8) + x] = (uint8_t)(x * 13 + y * 19);
            }
        }
        esp_vision_libs_transform_config_t c = transform();
        c.interpolation = i < 56 ? i / 14 : (i - 56) / 2;
        esp_vision_libs_point_t position = {0, 3};
        const esp_vision_libs_rect_t *region = NULL;
        switch (i < 56 ? i % 14 : 14 + (i - 56) % 2) {
        case 1: region = &roi; c.x_scale = 1.25f; c.y_scale = 0.5f; position.x = -3; break;
        case 2: position.x = -7; position.y = 19; break;
        case 3: c.alpha = 97; c.black_background = false; break;
        case 4: c.mirror_x = true; break;
        case 5: c.mirror_y = true; break;
        case 6: c.center = true; c.x_scale = c.y_scale = 0.5f; position.y = 0; break;
        case 7: c.aspect = ESP_VISION_LIBS_ASPECT_KEEP; position.y = 0; break;
        case 8: c.transpose = true; break;
        case 9: c.mask = &mask; break;
        case 10: c.color_palette = palette; c.color_palette_count = 256; break;
        case 11: c.rgb_channel = 1; break;
        case 12: c.alpha = 0; c.black_background = false; break;
        case 13: position.x = 100; position.y = -100; break;
        case 14: c.aspect = ESP_VISION_LIBS_ASPECT_EXPAND; break;
        case 15: c.aspect = ESP_VISION_LIBS_ASPECT_IGNORE; break;
        default: break;
        }
        esp_vision_libs_image_buffer_t a = {packed + GUARD, DW * DH * 2, DW, DH, DW * 2, ESP_VISION_LIBS_RGB565_LE};
        esp_vision_libs_image_buffer_t b = {padded + GUARD, (DW * 2 + 8) * (DH - 1) + DW * 2, DW, DH, DW * 2 + 8, ESP_VISION_LIBS_RGB565_LE};
        OK(esp_vision_libs_draw_image(context, &a, &operand, position, region, &c));
        OK(esp_vision_libs_draw_image(context, &b, &operand, position, region, &c));
        CHECK(memcmp(source, original, sizeof(source)) == 0);
        for (unsigned y = 0; y < DH; ++y) {
            CHECK(memcmp(packed + GUARD + y * DW * 2, padded + GUARD + y * (DW * 2 + 8), DW * 2) == 0);
            for (unsigned x = DW * 2; x < DW * 2 + 8; ++x) {
                CHECK(padded[GUARD + y * (DW * 2 + 8) + x] == 0xa5);
            }
        }
        for (unsigned j = 0; j < GUARD; ++j) {
            CHECK(packed[j] == 0xa5 && packed[sizeof(packed) - 1 - j] == 0xa5);
            CHECK(padded[j] == 0xa5 && padded[sizeof(padded) - 1 - j] == 0xa5);
        }
        const uint32_t actual = hash(packed + GUARD, DW * DH * 2);
        if (actual != golden[i]) {
            printf("draw case=%u interpolation=%d actual=%08x expected=%08x\n", i, c.interpolation, actual, golden[i]);
        }
        CHECK(actual == golden[i]);
    }
    OK(esp_vision_libs_context_destroy(&context));
    CHECK(test_port_blocks() == 0);
    return 0;
}

static int failures(void)
{
    _Alignas(16) uint8_t src[SW * SH * 2], dst[DW * DH * 2], saved[sizeof(dst)];
    memset(src, 0x56, sizeof(src));
    memset(dst, 0x9b, sizeof(dst));
    memcpy(saved, dst, sizeof(dst));
    esp_vision_libs_image_view_t view = {src, sizeof(src), SW, SH, SW * 2, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &view};
    esp_vision_libs_image_buffer_t output = {dst, sizeof(dst), DW, DH, DW * 2, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_transform_config_t c = transform();
    esp_vision_libs_point_t at = {0, 3};
    /* Every tiny arena either succeeds completely or leaves bytes untouched.
     * Repeating with the same context catches workspace marks not unwound. */
    unsigned oom = 0, success = 0;
    for (size_t size = 8; size <= 4096; size *= 2) {
        esp_vision_libs_context_config_t config = limits(size);
        esp_vision_libs_context_t context = NULL;
        OK(esp_vision_libs_context_create(&config, &context));
        const size_t live = test_port_blocks();
        esp_vision_libs_memory_info_t before, after;
        OK(esp_vision_libs_context_get_memory_info(context, &before));
        const esp_vision_libs_image_buffer_t original_output = output;
        esp_vision_libs_status_t prior = ESP_VISION_LIBS_OK;
        for (unsigned repeat = 0; repeat < 3; ++repeat) {
            memcpy(dst, saved, sizeof(dst));
            const esp_vision_libs_status_t status = esp_vision_libs_draw_image(context, &output, &operand, at, NULL, &c);
            CHECK(status == ESP_VISION_LIBS_OK || status == ESP_VISION_LIBS_NO_MEMORY);
            if (repeat) {
                CHECK(status == prior);
            }
            prior = status;
            if (status == ESP_VISION_LIBS_NO_MEMORY) {
                ++oom;
                CHECK(memcmp(dst, saved, sizeof(dst)) == 0);
                esp_vision_libs_transform_config_t noop = c;
                noop.alpha = 0;
                noop.black_background = false;
                OK(esp_vision_libs_draw_image(context, &output, &operand, at, NULL, &noop));
                CHECK(memcmp(dst, saved, sizeof(dst)) == 0);
            } else {
                ++success;
            }
            CHECK(test_port_blocks() == live);
            CHECK(memcmp(&output, &original_output, sizeof(output)) == 0);
            OK(esp_vision_libs_context_get_memory_info(context, &after));
            CHECK(after.owned_internal_current == before.owned_internal_current);
            CHECK(after.owned_psram_current == before.owned_psram_current);
        }
        OK(esp_vision_libs_context_destroy(&context));
        CHECK(test_port_blocks() == 0);
    }
    CHECK(oom && success);
    esp_vision_libs_context_config_t config = limits(65536);
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&config, &context));
    memcpy(dst, saved, sizeof(dst));
    const esp_vision_libs_image_buffer_t metadata = output;
    view.data = dst; view.size_bytes = sizeof(dst); view.width = DW; view.height = DH; view.stride_bytes = DW * 2;
    CHECK(esp_vision_libs_draw_image(context, &output, &operand, at, NULL, &c) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(memcmp(dst, saved, sizeof(dst)) == 0 && memcmp(&metadata, &output, sizeof(output)) == 0);
    view.data = src; view.size_bytes = sizeof(src); view.width = SW; view.height = SH; view.stride_bytes = SW * 2;
    output.capacity_bytes--;
    CHECK(esp_vision_libs_draw_image(context, &output, &operand, at, NULL, &c) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(memcmp(dst, saved, sizeof(dst)) == 0);
    output.capacity_bytes++;
    c.x_scale = NAN;
    CHECK(esp_vision_libs_draw_image(context, &output, &operand, at, NULL, &c) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(memcmp(dst, saved, sizeof(dst)) == 0);
    c = transform();
    OK(esp_vision_libs_draw_image(context, &output, &operand, at, NULL, &c));
    OK(esp_vision_libs_context_destroy(&context));
    CHECK(test_port_blocks() == 0);
    return 0;
}

static int layouts(void)
{
    esp_vision_libs_context_config_t config = limits(65536);
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&config, &context));
    _Alignas(16) uint8_t src[1024], original[1024], dst[2048];
    /* Odd widths, unaligned starting addresses and odd row padding must retain
     * exact public byte-layout semantics even when the direct path declines. */
    for (unsigned variant = 0; variant < 8; ++variant) {
        unsigned sw = variant & 1 ? 17 : 18, sh = 9;
        unsigned dw = variant & 1 ? 21 : 22, dh = 13;
        unsigned ss = sw * 2 + (variant & 2 ? 7 : 0);
        unsigned ds = dw * 2 + (variant & 2 ? 9 : 0);
        unsigned offset = GUARD + (variant & 4 ? 1 : 0);
        memset(src, 0xa5, sizeof(src));
        memset(dst, 0x6d, sizeof(dst));
        for (unsigned y = 0; y < sh; ++y) {
            for (unsigned x = 0; x < sw * 2; ++x) {
                src[offset + y * ss + x] = (uint8_t)(y * 31 + x * 17);
            }
        }
        memcpy(original, src, sizeof(src));
        const esp_vision_libs_image_view_t view = {src + offset, ss * (sh - 1) + sw * 2,
                                                   sw, sh, ss, ESP_VISION_LIBS_RGB565_LE
                                                  };
        const esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &view};
        esp_vision_libs_image_buffer_t output = {dst + offset, ds * (dh - 1) + dw * 2,
                                                 dw, dh, ds, ESP_VISION_LIBS_RGB565_LE
                                                };
        esp_vision_libs_transform_config_t c = transform();
        c.x_scale = c.y_scale = 1;
        c.black_background = false;
        OK(esp_vision_libs_draw_image(context, &output, &operand,
        (esp_vision_libs_point_t) {
            2, 1
        }, NULL, &c));
        for (unsigned i = 0; i < sizeof(dst); ++i) {
            uint8_t expected = 0x6d;
            if (i >= offset) {
                unsigned y = (i - offset) / ds, x = (i - offset) % ds;
                if (y >= 1 && y < sh + 1 && x >= 4 && x < 4 + sw * 2) {
                    expected = src[offset + (y - 1) * ss + x - 4];
                }
            }
            CHECK(dst[i] == expected);
        }
        CHECK(memcmp(src, original, sizeof(src)) == 0);
    }
    OK(esp_vision_libs_context_destroy(&context));
    CHECK(test_port_blocks() == 0);
    return 0;
}

static int roi_commit(void)
{
    esp_vision_libs_context_config_t config = limits(65536);
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&config, &context));
    uint8_t src[7 * 5 * 2], dst[17 * 5 + GUARD * 2];
    for (unsigned i = 0; i < sizeof(src); ++i) {
        src[i] = (uint8_t)(i * 37);
    }
    const esp_vision_libs_image_view_t view = {src, sizeof(src), 7, 5, 14, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_mask_config_t c = {NULL};
    const esp_vision_libs_rect_t rectangles[] = {{2, 1, 3, 2}, {0, 0, 1, 1}, {6, 4, 1, 1}, {0, 0, 7, 5}};
    for (unsigned r = 0; r < sizeof(rectangles) / sizeof(rectangles[0]); ++r) {
        const esp_vision_libs_rect_t *roi = &rectangles[r];
        memset(dst, 0x6d, sizeof(dst));
        esp_vision_libs_image_buffer_t output = {dst + GUARD, 17 * 4 + 14, 7, 5, 17, ESP_VISION_LIBS_RGB565_LE};
        OK(esp_vision_libs_image_invert(context, &view, roi, &c, &output));
        for (unsigned i = 0; i < sizeof(dst); ++i) {
            uint8_t expected = 0x6d;
            if (i >= GUARD && i < GUARD + 17 * 5) {
                int y = (i - GUARD) / 17, x = (i - GUARD) % 17;
                if (x < 14) {
                    expected = src[y * 14 + x];
                    if (x / 2 >= roi->x && x / 2 < roi->x + roi->width && y >= roi->y && y < roi->y + roi->height) {
                        expected = (uint8_t)~expected;
                    }
                }
            }
            CHECK(dst[i] == expected);
        }
    }
    OK(esp_vision_libs_context_destroy(&context));
    CHECK(test_port_blocks() == 0);
    return 0;
}

static int bounded_workspace(void)
{
    const unsigned sw = 320, sh = 240, dw = 240, dh = 240;
    const size_t source_size = sw * sh * 2, size = dw * dh * 2;
    uint8_t *source = malloc(source_size), *direct = malloc(size);
    uint8_t *padded = malloc((dw * 2 + 8) * dh);
    CHECK(source && direct && padded);
    for (size_t i = 0; i < source_size; ++i) {
        source[i] = (uint8_t)((i * 37u + (i / 17u) * 71u) ^ (i >> 3));
    }
    const uint32_t original = hash(source, source_size);
    const esp_vision_libs_image_view_t view = {source, source_size, sw, sh, sw * 2, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &view};
    esp_vision_libs_image_buffer_t a = {direct, size, dw, dh, dw * 2, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_image_buffer_t b = {padded, (dw * 2 + 8) * (dh - 1) + dw * 2, dw, dh, dw * 2 + 8, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_context_config_t small = limits(2048), large = limits(524288);
    esp_vision_libs_context_t context = NULL, reference = NULL;
    OK(esp_vision_libs_context_create(&small, &context));
    OK(esp_vision_libs_context_create(&large, &reference));
    esp_vision_libs_memory_info_t before, after, staged;
    OK(esp_vision_libs_context_get_memory_info(context, &before));
    const size_t allocations = test_port_calls(), blocks = test_port_blocks();
    for (unsigned interpolation = 0; interpolation < 4; ++interpolation) {
        for (unsigned repeat = 0; repeat < 3; ++repeat) {
            memset(direct, 0, size);
            memset(padded, 0, (dw * 2 + 8) * dh);
            esp_vision_libs_transform_config_t c = transform();
            c.interpolation = interpolation;
            OK(esp_vision_libs_draw_image(context, &a, &operand, (esp_vision_libs_point_t) {
                0, 30
            }, NULL, &c));
            OK(esp_vision_libs_draw_image(reference, &b, &operand, (esp_vision_libs_point_t) {
                0, 30
            }, NULL, &c));
            for (unsigned y = 0; y < dh; ++y) {
                CHECK(memcmp(direct + y * dw * 2, padded + y * (dw * 2 + 8), dw * 2) == 0);
            }
            CHECK(hash(source, source_size) == original);
            CHECK(test_port_calls() == allocations && test_port_blocks() == blocks);
        }
    }
    OK(esp_vision_libs_context_get_memory_info(context, &after));
    OK(esp_vision_libs_context_get_memory_info(reference, &staged));
    CHECK(after.owned_internal_current == before.owned_internal_current);
    CHECK(after.workspace_internal_high_water <= small.workspace_internal_bytes);
    CHECK(staged.workspace_internal_high_water >= source_size + size);
    printf("DRAW_BUFFERS_WORKSPACE direct=%zu staged=%zu\n",
           after.workspace_internal_high_water, staged.workspace_internal_high_water);
    OK(esp_vision_libs_context_destroy(&context));
    OK(esp_vision_libs_context_destroy(&reference));
    CHECK(test_port_blocks() == 0);
    free(source); free(direct); free(padded);
    return 0;
}

static int fill_and_shape_mask(void)
{
    const esp_vision_libs_context_config_t config = limits(65536);
    const esp_vision_libs_context_config_t empty = limits(0);
    esp_vision_libs_context_t context = NULL, direct = NULL;
    OK(esp_vision_libs_context_create(&config, &context));
    OK(esp_vision_libs_context_create(&empty, &direct));
    _Alignas(16) uint8_t data[1024], expected[sizeof(data)];
    const esp_vision_libs_color_t ink = {197, 197, 197};
    const esp_vision_libs_mask_config_t unmasked = {NULL};
    const esp_vision_libs_draw_config_t fill = {.color = ink, .thickness = 1, .fill = true};
    for (unsigned format = ESP_VISION_LIBS_GRAY1; format <= ESP_VISION_LIBS_RGB565_LE; ++format) {
        for (unsigned variant = 0; variant < 4; ++variant) {
            const unsigned width = variant & 1 ? 99 : 31, height = 3;
            const unsigned bytes = format == ESP_VISION_LIBS_RGB565_LE ? 2 : 1;
            const unsigned row = format == ESP_VISION_LIBS_GRAY1 ? (width + 31) / 32 * 4 : width * bytes;
            const unsigned stride = row + (variant & 2 ? 5 : 0);
            const unsigned offset = GUARD + (variant & 2 ? 1 : 0);
            const esp_vision_libs_rect_t rect = {3, -1, width - 6, 3};
            esp_vision_libs_image_buffer_t image = {
                data + offset, stride * (height - 1) + row, width, height, stride, format
            };
            for (unsigned op = 0; op < 3; ++op) {
                memset(data, 0xa5, sizeof(data));
                memcpy(expected, data, sizeof(data));
                for (unsigned y = 0; y < height; ++y) {
                    uint8_t *dst = expected + offset + y * stride;
                    for (unsigned x = 0; x < width; ++x) {
                        const bool inside = x >= 3 && x < width - 3 && y < 2;
                        if ((op == 1 && !inside) || (op == 2 && inside)) {
                            continue;
                        }
                        if (format == ESP_VISION_LIBS_GRAY1) {
                            const unsigned bit = 1U << (x % 8);
                            dst[x / 8] = op == 2 ? dst[x / 8] & ~bit : dst[x / 8] | bit;
                        } else if (format == ESP_VISION_LIBS_GRAY8) {
                            dst[x] = op == 2 ? 0 : 197;
                        } else {
                            dst[2 * x] = op == 2 ? 0 : 0x38;
                            dst[2 * x + 1] = op == 2 ? 0 : 0xc6;
                        }
                    }
                }
                if (op == 0) {
                    OK(esp_vision_libs_draw_clear(direct, &image, ink, &unmasked));
                } else if (op == 1) {
                    OK(esp_vision_libs_draw_rectangle(direct, &image, &rect, &fill));
                } else {
                    OK(esp_vision_libs_image_mask_rectangle(context, &image, &rect));
                }
                CHECK(memcmp(data, expected, sizeof(data)) == 0);
            }
        }
    }
    esp_vision_libs_memory_info_t memory;
    OK(esp_vision_libs_context_get_memory_info(direct, &memory));
    CHECK(memory.workspace_internal_high_water == 0 && memory.workspace_psram_high_water == 0);
    OK(esp_vision_libs_context_destroy(&direct));
    OK(esp_vision_libs_context_destroy(&context));
    CHECK(test_port_blocks() == 0);
    return 0;
}

static int shape_mask_workspace(void)
{
    enum { WIDTH = 32, HEIGHT = 24, STRIDE = WIDTH * 2 + 4 };
    _Alignas(size_t) uint8_t packed[WIDTH * HEIGHT * 2], padded[STRIDE * HEIGHT];
    const esp_vision_libs_image_buffer_t base = {
        packed, sizeof(packed), WIDTH, HEIGHT, WIDTH * 2, ESP_VISION_LIBS_RGB565_LE
    };
    esp_vision_libs_image_buffer_t canvas = {
        padded, sizeof(padded), WIDTH, HEIGHT, STRIDE, ESP_VISION_LIBS_RGB565_LE
    };
    const esp_vision_libs_rect_t rect = {2, 4, 21, 12};
    const esp_vision_libs_circle_geometry_t circle = {17, 8, 5};
    const esp_vision_libs_ellipse_geometry_t ellipse = {16, 12, 10, 3, 32};
    size_t packed_workspace, padded_workspace;
    OK(esp_vision_libs_image_mask_workspace(&base, &packed_workspace));
    OK(esp_vision_libs_image_mask_workspace(&canvas, &padded_workspace));
    CHECK(packed_workspace >= HEIGHT * 4 && packed_workspace < sizeof(packed));
    CHECK(padded_workspace >= sizeof(packed) + packed_workspace);
    size_t unchanged = 123;
    esp_vision_libs_image_buffer_t invalid = canvas;
    invalid.capacity_bytes = WIDTH;
    CHECK(esp_vision_libs_image_mask_workspace(&invalid, &unchanged) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(unchanged == 123);
    CHECK(esp_vision_libs_image_mask_workspace(&base, (size_t *)packed) == ESP_VISION_LIBS_INVALID_ARGUMENT);

    const esp_vision_libs_context_config_t small_config = limits(0);
    const esp_vision_libs_context_config_t packed_config = limits(packed_workspace);
    const esp_vision_libs_context_config_t padded_config = limits(padded_workspace);
    esp_vision_libs_context_t small = NULL, direct = NULL, staged = NULL;
    OK(esp_vision_libs_context_create(&small_config, &small));
    OK(esp_vision_libs_context_create(&packed_config, &direct));
    OK(esp_vision_libs_context_create(&padded_config, &staged));
    const size_t allocation_calls = test_port_calls();
    for (unsigned op = 0; op < 3; ++op) {
        memset(packed, 0xe6, sizeof(packed));
        memset(padded, 0xe6, sizeof(padded));
        esp_vision_libs_image_buffer_t pixels = base;
        if (op == 0) {
            CHECK(esp_vision_libs_image_mask_rectangle(small, &pixels, &rect) == ESP_VISION_LIBS_NO_MEMORY);
            OK(esp_vision_libs_image_mask_rectangle(direct, &pixels, &rect));
            OK(esp_vision_libs_image_mask_rectangle(staged, &canvas, &rect));
        } else if (op == 1) {
            OK(esp_vision_libs_image_mask_circle(direct, &pixels, &circle));
            OK(esp_vision_libs_image_mask_circle(staged, &canvas, &circle));
        } else {
            OK(esp_vision_libs_image_mask_ellipse(direct, &pixels, &ellipse));
            OK(esp_vision_libs_image_mask_ellipse(staged, &canvas, &ellipse));
        }
        CHECK(packed[0] == 0 && packed[1] == 0);
        for (unsigned y = 0; y < HEIGHT; ++y) {
            CHECK(memcmp(packed + y * WIDTH * 2, padded + y * STRIDE, WIDTH * 2) == 0);
            for (unsigned x = WIDTH * 2; x < STRIDE; ++x) {
                CHECK(padded[y * STRIDE + x] == 0xe6);
            }
        }
    }
    CHECK(test_port_calls() == allocation_calls);
    esp_vision_libs_memory_info_t memory;
    OK(esp_vision_libs_context_get_memory_info(direct, &memory));
    CHECK(memory.workspace_internal_high_water >= HEIGHT * 4);
    CHECK(memory.workspace_internal_high_water <= packed_workspace);
    OK(esp_vision_libs_context_destroy(&staged));
    OK(esp_vision_libs_context_destroy(&direct));
    OK(esp_vision_libs_context_destroy(&small));
    CHECK(test_port_blocks() == 0);
    return 0;
}

static int clear_mask_without_workspace(void)
{
    const esp_vision_libs_context_config_t config = limits(0);
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&config, &context));
    uint8_t data[13], expected[sizeof(data)];
    const uint8_t mask[] = {127, 128, 255, 0, 78, 0, 0, 255, 127, 254, 1};
    const esp_vision_libs_image_view_t mask_view = {mask, sizeof(mask), 5, 2, 6, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_mask_config_t masked = {&mask_view};
    esp_vision_libs_image_buffer_t image = {data + 1, 12, 5, 2, 7, ESP_VISION_LIBS_GRAY8};
    memset(data, 0xa5, sizeof(data));
    memcpy(expected, data, sizeof(data));
    for (unsigned y = 0; y < 2; ++y) {
        for (unsigned x = 0; x < 5; ++x) {
            if (mask[y * 6 + x] > 127) {
                expected[1 + y * 7 + x] = 0;
            }
        }
    }
    const esp_vision_libs_color_t black = {0, 0, 0};
    OK(esp_vision_libs_draw_clear(context, &image, black, &masked));
    CHECK(memcmp(data, expected, sizeof(data)) == 0);
    esp_vision_libs_memory_info_t memory;
    OK(esp_vision_libs_context_get_memory_info(context, &memory));
    CHECK(memory.workspace_internal_high_water == 0 && memory.workspace_psram_high_water == 0);
    OK(esp_vision_libs_context_destroy(&context));
    CHECK(test_port_blocks() == 0);
    return 0;
}

static int masked_draw_rows(void)
{
    enum { W = 99, H = 3, STORAGE = (2 * W + 7) * H + 2 };
    const esp_vision_libs_context_config_t config = limits(0);
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&config, &context));
    uint8_t mask[STORAGE], data[STORAGE], expected[STORAGE], initial_mask[STORAGE];
    const size_t row_bytes[] = {(W + 31) / 32 * 4, W, 2 * W};
    for (unsigned mask_format = ESP_VISION_LIBS_GRAY1; mask_format <= ESP_VISION_LIBS_RGB565_LE; ++mask_format) {
        const size_t mask_stride = row_bytes[mask_format] + 7;
        memset(mask, 0xff, sizeof(mask));
        for (unsigned y = 0; y < H; ++y) {
            uint8_t *row = mask + 1 + y * mask_stride;
            for (unsigned x = 0; x < W; ++x) {
                /* Empty and full words, sparse words and a partial last word. */
                const bool selected = x >= 32 && (x < 64 || (x + y) % 5 == 0);
                if (mask_format == ESP_VISION_LIBS_GRAY1) {
                    if (!selected) {
                        row[x / 8] &= ~(1U << (x % 8));
                    }
                } else if (mask_format == ESP_VISION_LIBS_GRAY8) {
                    row[x] = selected ? 128 : 127;
                } else {
                    row[2 * x] = selected ? 0xff : 0;
                    row[2 * x + 1] = row[2 * x];
                }
            }
        }
        memcpy(initial_mask, mask, sizeof(mask));
        const esp_vision_libs_image_view_t view = {
            mask + 1, sizeof(mask) - 1, W, H, mask_stride, mask_format
        };
        const esp_vision_libs_mask_config_t masked = {&view};
        for (unsigned format = ESP_VISION_LIBS_GRAY1; format <= ESP_VISION_LIBS_RGB565_LE; ++format) {
            const size_t stride = row_bytes[format] + 7;
            esp_vision_libs_image_buffer_t destination = {
                data + 1, sizeof(data) - 1, W, H, stride, format
            };
            for (unsigned white = 0; white < 2; ++white) {
                memset(data, 0x56, sizeof(data));
                memcpy(expected, data, sizeof(data));
                for (unsigned y = 0; y < H; ++y) {
                    uint8_t *row = expected + 1 + y * stride;
                    for (unsigned x = 32; x < W; ++x) {
                        if (x >= 64 && (x + y) % 5) {
                            continue;
                        }
                        if (format == ESP_VISION_LIBS_GRAY1) {
                            const unsigned bit = 1U << (x % 8);
                            row[x / 8] = white ? row[x / 8] | bit : row[x / 8] & ~bit;
                        } else if (format == ESP_VISION_LIBS_GRAY8) {
                            row[x] = white ? 0xff : 0;
                        } else {
                            row[2 * x] = white ? 0xff : 0;
                            row[2 * x + 1] = row[2 * x];
                        }
                    }
                }
                const uint8_t channel = white ? 0xff : 0;
                const esp_vision_libs_color_t color = {channel, channel, channel};
                OK(esp_vision_libs_draw_clear(context, &destination, color, &masked));
                CHECK(memcmp(data, expected, sizeof(data)) == 0);
                CHECK(memcmp(mask, initial_mask, sizeof(mask)) == 0);
            }
        }
    }
    OK(esp_vision_libs_context_destroy(&context));
    CHECK(test_port_blocks() == 0);
    return 0;
}

static int direct_composite_matches_imlib(void)
{
    enum { WIDTH = 77, HEIGHT = 4, STRIDE = WIDTH * 2 + 5, BYTES = STRIDE * HEIGHT + 2 };
    uint8_t input[BYTES], output[BYTES], reference[BYTES], mask[BYTES], palette[256];
    esp_vision_libs_context_t context = NULL;
    const esp_vision_libs_context_config_t limits_with_workspace = limits(32768);
    OK(esp_vision_libs_context_create(&limits_with_workspace, &context));
    const size_t blocks = test_port_blocks();
    const esp_vision_libs_point_t placements[] = {{7, -1}, {-5, 2}};
    memset(palette, 255, sizeof(palette));
    for (size_t i = 0; i < sizeof(input); ++i) {
        input[i] = ((i * 37u + i / 11u) ^ (i >> 2));
    }
    for (unsigned format = ESP_VISION_LIBS_GRAY8; format <= ESP_VISION_LIBS_RGB565_LE; ++format) {
        const esp_vision_libs_image_view_t source = {input + 1, BYTES - 2, WIDTH, HEIGHT, STRIDE, format};
        const esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &source};
        esp_vision_libs_image_buffer_t dst = {output + 1, BYTES - 2, WIDTH, HEIGHT, STRIDE, format};
        esp_vision_libs_image_buffer_t oracle = {reference + 1, BYTES - 2, WIDTH, HEIGHT, STRIDE, format};
        for (unsigned mask_format = ESP_VISION_LIBS_GRAY1; mask_format <= ESP_VISION_LIBS_RGB888; ++mask_format) {
            const esp_vision_libs_image_view_t view = {mask + 1, BYTES - 2, WIDTH, HEIGHT, STRIDE, mask_format};
            memset(mask, 0, sizeof(mask));
            for (unsigned y = 0; y < HEIGHT; ++y) {
                uint8_t *row = mask + 1 + y * STRIDE;
                for (unsigned x = 0; x < WIDTH; ++x) {
                    const bool selected = x < 36 || (x > 55 && (x + y) % 3 == 0);
                    if (mask_format == ESP_VISION_LIBS_GRAY1) {
                        row[x / 8] |= (unsigned)selected << (x % 8);
                    } else if (mask_format == ESP_VISION_LIBS_GRAY8) {
                        row[x] = selected ? 128 : 127;
                    } else {
                        row[x * 2] = row[x * 2 + 1] = selected ? 255 : 0;
                    }
                }
            }
            for (unsigned black = 0; black < 2; ++black) {
                for (unsigned alpha = 0; alpha <= 255; ++alpha) {
                    for (size_t i = 0; i < sizeof(output); ++i) {
                        output[i] = (i * 13u + alpha * 19u) ^ (i >> 3);
                    }
                    memcpy(reference, output, sizeof(output));
                    esp_vision_libs_transform_config_t c = transform();
                    c.x_scale = c.y_scale = 1;
                    c.alpha = alpha;
                    c.black_background = black;
                    c.mask = mask_format == ESP_VISION_LIBS_RGB888 ? NULL : &view;
                    const esp_vision_libs_rect_t roi = {3, 1, WIDTH - 3, HEIGHT - 1};
                    const esp_vision_libs_point_t placement = placements[alpha & 1];
                    OK(esp_vision_libs_draw_image(NULL, &dst, &operand, placement, &roi, &c));
                    CHECK(test_port_blocks() == blocks);

                    /* A constant 255 palette preserves each alpha, but goes through imlib's staged draw. */
                    c.alpha_palette = palette;
                    c.alpha_palette_count = sizeof(palette);
                    CHECK(esp_vision_libs_draw_image(NULL, &dst, &operand, placement, &roi, &c) ==
                          ESP_VISION_LIBS_UNSUPPORTED);
                    OK(esp_vision_libs_draw_image(context, &oracle, &operand, placement, &roi, &c));
                    CHECK(memcmp(output, reference, sizeof(output)) == 0);
                }
            }
        }
    }
    OK(esp_vision_libs_context_destroy(&context));
    CHECK(test_port_blocks() == 0);
    return 0;
}

static int draw_shape(unsigned operation, esp_vision_libs_context_t context,
                      esp_vision_libs_image_buffer_t *image)
{
    const esp_vision_libs_segment_t line = {{2, 3}, {23, 19}};
    const esp_vision_libs_circle_geometry_t circle = {17, 13, 9};
    const esp_vision_libs_ellipse_geometry_t ellipse = {17, 13, 11, 5, 37};
    const esp_vision_libs_point_t center = {14, 15};
    const esp_vision_libs_point_t corners[] = {{2, 3}, {27, 5}, {24, 22}, {3, 28}};
    const esp_vision_libs_draw_keypoint_t points[] = {{7, 8, 30}, {23, 19, 180}};
    const esp_vision_libs_marker_config_t marker = {{{96, 172, 52}, 1, false}, 10};
    const esp_vision_libs_marker_config_t outline = {{{96, 172, 52}, 1, false}, 0};
    const esp_vision_libs_draw_config_t filled = {{96, 172, 52}, 1, true};
    const esp_vision_libs_draw_config_t stroke = {{96, 172, 52}, 2, false};
    const esp_vision_libs_text_config_t text = {.color = {96, 172, 52}, .scale = 1, .mono_space = true};
    const esp_vision_libs_bytes_view_t bytes = {(const uint8_t *)"CV rows", 7};
    switch (operation) {
    case 0: return esp_vision_libs_draw_arrow(context, image, &line, &marker);
    case 1: return esp_vision_libs_draw_circle(context, image, &circle, &filled);
    case 2: return esp_vision_libs_draw_cross(context, image, center, &marker);
    case 3: return esp_vision_libs_draw_ellipse(context, image, &ellipse, &filled);
    case 4: return esp_vision_libs_draw_keypoints(context, image, points, 2, &marker);
    case 5: return esp_vision_libs_draw_line(context, image, &line, &stroke);
    case 6: return esp_vision_libs_draw_polyline(context, image, corners, 4, &outline);
    case 7: return esp_vision_libs_draw_text(context, image, center, bytes, &text);
    default: return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
}

static int draw_packed_shapes_without_workspace(void)
{
    enum { WIDTH = 31, HEIGHT = 29, PAD = 4, MAX_ROW = WIDTH * 2 };
    _Alignas(4) uint8_t packed[GUARD * 2 + MAX_ROW * HEIGHT];
    uint8_t padded[GUARD * 2 + (MAX_ROW + PAD) * HEIGHT];
    const esp_vision_libs_context_config_t empty = limits(0), staged = limits(65536);
    esp_vision_libs_context_t context = NULL, reference = NULL;
    OK(esp_vision_libs_context_create(&empty, &context));
    OK(esp_vision_libs_context_create(&staged, &reference));
    const size_t native_row[] = {(WIDTH + 31) / 32 * 4, WIDTH, WIDTH * 2};
    for (unsigned format = ESP_VISION_LIBS_GRAY1; format <= ESP_VISION_LIBS_RGB565_LE; ++format) {
        const size_t row = native_row[format], stride = row + PAD;
        const size_t offset = format == ESP_VISION_LIBS_RGB565_LE ? GUARD - 2 : GUARD;
        esp_vision_libs_image_buffer_t direct = {packed + offset, row * HEIGHT, WIDTH, HEIGHT, row, format};
        esp_vision_libs_image_buffer_t oracle = {padded + GUARD, stride * HEIGHT, WIDTH, HEIGHT, stride, format};
        size_t workspace = 1;
        OK(esp_vision_libs_draw_rectangle_workspace(&direct, &workspace));
        CHECK(workspace == 0);
        OK(esp_vision_libs_draw_rectangle_workspace(&oracle, &workspace));
        CHECK(workspace >= row * HEIGHT);
        for (unsigned op = 0; op < 8; ++op) {
            memset(packed, 0xa5, sizeof(packed));
            memset(padded, 0xa5, sizeof(padded));
            for (unsigned y = 0; y < HEIGHT; ++y) {
                for (size_t x = 0; x < row; ++x) {
                    packed[offset + y * row + x] = padded[GUARD + y * stride + x] = x * 17 + y * 13;
                }
            }
            const size_t calls = test_port_calls();
            OK(draw_shape(op, context, &direct));
            CHECK(test_port_calls() == calls);
            OK(draw_shape(op, reference, &oracle));
            for (unsigned y = 0; y < HEIGHT; ++y) {
                CHECK(!memcmp(packed + offset + y * row, padded + GUARD + y * stride, row));
                for (size_t x = row; x < stride; ++x) {
                    CHECK(padded[GUARD + y * stride + x] == 0xa5);
                }
            }
            CHECK(packed[offset - 1] == 0xa5 && packed[offset + row * HEIGHT] == 0xa5);
        }
    }
    OK(esp_vision_libs_context_destroy(&reference));
    OK(esp_vision_libs_context_destroy(&context));
    CHECK(test_port_blocks() == 0);
    return 0;
}

static int indexed_draw_contract(void)
{
    enum { W = 47, H = 37, STRIDE = W * 2 + 5, SPAN = (H - 1) * STRIDE + W * 2 };
    uint8_t pixels[31 * 23], dst[SPAN + 2], expected[SPAN + 2], alpha[256];
    uint16_t palette[256];
    for (size_t i = 0; i < sizeof(pixels); ++i) {
        pixels[i] = (i * 73u + i / 31) & 255;
    }
    for (unsigned i = 0; i < 256; ++i) {
        palette[i] = i * 1733u;
        alpha[i] = i;
    }
    esp_vision_libs_image_view_t src = {pixels, sizeof(pixels), 29, 23, 31, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &src};
    esp_vision_libs_image_buffer_t out = {dst + 1, SPAN, W, H, STRIDE, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_image_buffer_t ref = out;
    ref.data = expected + 1;
    esp_vision_libs_context_t fast = NULL, staged = NULL;
    esp_vision_libs_context_config_t budget = limits(0);
    OK(esp_vision_libs_context_create(&budget, &fast));
    budget = limits(32768);
    OK(esp_vision_libs_context_create(&budget, &staged));
    esp_vision_libs_transform_config_t c = transform();
    c.color_palette = palette;
    c.color_palette_count = 256;
    c.alpha_palette = alpha;
    c.alpha_palette_count = 256;
    c.interpolation = ESP_VISION_LIBS_NEAREST;
    const esp_vision_libs_rect_t region = {2, 1, 23, 21};
    const esp_vision_libs_point_t placements[] = {{0, 0}, {7, 3}, {-9, -4}, {35, 32}, {-96, 12}};
    const float scales[] = {1, 0.625f, 1.5f, 2.33f};
    const unsigned opacities[] = {0, 1, 7, 8, 127, 128, 252, 255};
    for (int flags = 0; flags < 16; ++flags) {
        c.mirror_x = flags & 1;
        c.mirror_y = flags & 2;
        c.black_background = flags & 4;
        const esp_vision_libs_rect_t *roi = (flags & 8) ? &region : NULL;
        for (unsigned i = 0; i < 4; ++i) {
            c.x_scale = scales[i];
            c.y_scale = scales[(i + 1) % 4];
            for (unsigned j = 0; j < 5; ++j) {
                for (unsigned k = 0; k < 8; ++k) {
                    c.alpha = opacities[k];
                    memset(dst, 0x97, sizeof(dst));
                    memcpy(expected, dst, sizeof(dst));
                    size_t bytes = SIZE_MAX;
                    c.extract_channel_first = false;
                    OK(esp_vision_libs_draw_image_workspace(&out, &operand, placements[j], roi, &c, &bytes));
                    CHECK(bytes == 0);
                    OK(esp_vision_libs_draw_image(fast, &out, &operand, placements[j], roi, &c));
                    // Channel extraction is a no-op for GRAY8 with rgb_channel=-1.
                    // It forces the staged imlib path, including its clipping and mirror rules.
                    c.extract_channel_first = true;
                    OK(esp_vision_libs_draw_image(staged, &ref, &operand, placements[j], roi, &c));
                    CHECK(!memcmp(dst, expected, sizeof(dst)));
                }
            }
        }
    }
    c.extract_channel_first = false;
    memset(alpha, 0, sizeof(alpha));
    memset(dst, 0x89, sizeof(dst));
    memcpy(expected, dst, sizeof(dst));
    OK(esp_vision_libs_draw_image(fast, &out, &operand, placements[0], NULL, &c));
    CHECK(!memcmp(dst, expected, sizeof(dst)));
    --out.capacity_bytes;
    CHECK(esp_vision_libs_draw_image(fast, &out, &operand, placements[0], NULL, &c) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(!memcmp(dst, expected, sizeof(dst)));
    OK(esp_vision_libs_context_destroy(&fast));
    OK(esp_vision_libs_context_destroy(&staged));
    return 0;
}

static int palette_strip_on_large_canvas(void)
{
    enum { WIDTH = 320, HEIGHT = 320, STRIDE = WIDTH * 2 + 6, STRIP_W = 33, STRIP_H = 13 };
    static uint8_t canvas[STRIDE * HEIGHT];
    uint8_t texture[STRIP_W * STRIP_H], opacity[256];
    uint16_t palette[256];
    for (size_t i = 0; i < sizeof(texture); ++i) {
        texture[i] = 17 * i + i / STRIP_W;
    }
    for (size_t i = 0; i < 256; ++i) {
        palette[i] = 251 * i;
        opacity[i] = i;
    }
    const esp_vision_libs_image_view_t view = {
        texture, sizeof(texture), STRIP_W, STRIP_H, STRIP_W, ESP_VISION_LIBS_GRAY8
    };
    const esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &view};
    const esp_vision_libs_rect_t roi = {3, 2, 29, 9};
    esp_vision_libs_image_buffer_t destination = {
        canvas, sizeof(canvas), WIDTH, HEIGHT, STRIDE, ESP_VISION_LIBS_RGB565_LE
    };
    esp_vision_libs_transform_config_t draw = transform();
    draw.black_background = false;
    draw.x_scale = 1.5f;
    draw.y_scale = 1.25f;
    draw.interpolation = ESP_VISION_LIBS_BILINEAR;
    draw.color_palette = palette;
    draw.color_palette_count = 256;
    draw.alpha_palette = opacity;
    draw.alpha_palette_count = 256;
    const esp_vision_libs_point_t placements[] = {{25, 200}, {-6, -4}, {309, 316}, {0, 325}};
    // Full-canvas reference hashes from 9b172035's staged draw implementation.
    static const uint32_t expected[] = {0x12b94063, 0xa009ea55, 0xb9751a27, 0x4cb10605};
    for (size_t i = 0; i < sizeof(placements) / sizeof(*placements); ++i) {
        for (size_t j = 0; j < sizeof(canvas); ++j) {
            canvas[j] = 19 * j + j / STRIDE;
        }
        draw.mirror_x = i & 1;
        size_t bytes;
        OK(esp_vision_libs_draw_image_workspace(&destination, &operand, placements[i], &roi, &draw, &bytes));
        CHECK(i == 3 ? bytes == 0 : bytes > 0 && bytes < 12 * 1024);
        esp_vision_libs_context_config_t config = limits(bytes);
        esp_vision_libs_context_t context = NULL;
        OK(esp_vision_libs_context_create(&config, &context));
        OK(esp_vision_libs_draw_image(context, &destination, &operand, placements[i], &roi, &draw));
        CHECK(hash(canvas, sizeof(canvas)) == expected[i]);
        esp_vision_libs_memory_info_t memory;
        OK(esp_vision_libs_context_get_memory_info(context, &memory));
        printf("PALETTE_STRIP case=%zu reservation=%zu high_water=%zu\n",
               i, bytes, memory.workspace_internal_high_water);
        OK(esp_vision_libs_context_destroy(&context));
        CHECK(test_port_blocks() == 0);
    }
    // Underprovision each stage in turn. A failure must preserve the whole canvas.
    const size_t capacities[] = {512, 7400, 8100};
    draw.mirror_x = false;
    for (size_t i = 0; i < sizeof(capacities) / sizeof(*capacities); ++i) {
        for (size_t j = 0; j < sizeof(canvas); ++j) {
            canvas[j] = 19 * j + j / STRIDE;
        }
        const uint32_t before = hash(canvas, sizeof(canvas));
        esp_vision_libs_context_config_t config = limits(capacities[i]);
        esp_vision_libs_context_t context = NULL;
        OK(esp_vision_libs_context_create(&config, &context));
        CHECK(esp_vision_libs_draw_image(context, &destination, &operand, placements[0], &roi, &draw) ==
              ESP_VISION_LIBS_NO_MEMORY);
        CHECK(hash(canvas, sizeof(canvas)) == before);
        esp_vision_libs_transform_config_t transparent = draw;
        transparent.alpha = 0;
        OK(esp_vision_libs_draw_image(context, &destination, &operand, placements[0], &roi, &transparent));
        CHECK(hash(canvas, sizeof(canvas)) == before);
        OK(esp_vision_libs_context_destroy(&context));
        CHECK(test_port_blocks() == 0);
    }
    return 0;
}

static int eye_crop_rows(void)
{
    enum { SW_EYE = 240, SH_EYE = 320, DW_EYE = 48, DH_EYE = 32, PAD_EYE = 2 };
    static uint8_t pixels[SW_EYE * SH_EYE * 2];
    static uint8_t padded[(SW_EYE * 2 + PAD_EYE) * SH_EYE];
    uint8_t output[DW_EYE * DH_EYE];
    for (size_t i = 0; i < sizeof(pixels); ++i) {
        pixels[i] = i * 73 + i / 13 + i / 371;
    }
    for (unsigned y = 0; y < SH_EYE; ++y) {
        memcpy(padded + y * (SW_EYE * 2 + PAD_EYE), pixels + y * SW_EYE * 2, SW_EYE * 2);
    }
    esp_vision_libs_image_buffer_t destination = {
        output, sizeof(output), DW_EYE, DH_EYE, DW_EYE, ESP_VISION_LIBS_GRAY8
    };
    esp_vision_libs_transform_config_t draw = transform();
    draw.black_background = false;
    draw.interpolation = ESP_VISION_LIBS_BILINEAR;
    const esp_vision_libs_point_t sizes[] = {{11, 17}, {31, 19}, {48, 32}, {57, 39}, {95, 70}, {180, 145}};
    const esp_vision_libs_point_t positions[] = {{0, 0}, {-1, -2}, {2, 1}};
    uint32_t hash_all = 2166136261U;
    for (size_t i = 0; i < sizeof(sizes) / sizeof(*sizes); ++i) {
        const int width = sizes[i].x, height = sizes[i].y;
        const esp_vision_libs_point_t origins[] = {{0, 0}, {SW_EYE - width, SH_EYE - height}, {17, 59}, {1, 1}};
        draw.x_scale = 48.0f / (width - 0.27f);
        draw.y_scale = 32.0f / (height - 0.41f);
        for (size_t j = 0; j < sizeof(origins) / sizeof(*origins); ++j) {
            const esp_vision_libs_rect_t roi = {origins[j].x, origins[j].y, width, height};
            for (size_t k = 0; k < sizeof(positions) / sizeof(*positions); ++k) {
                for (unsigned pad = 0; pad <= 1; ++pad) {
                    const esp_vision_libs_image_view_t source = {
                        pad ? padded : pixels, pad ? sizeof(padded) : sizeof(pixels),
                        SW_EYE, SH_EYE, SW_EYE * 2 + pad * PAD_EYE, ESP_VISION_LIBS_RGB565_LE
                    };
                    const esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &source};
                    size_t bytes;
                    OK(esp_vision_libs_draw_image_workspace(&destination, &operand, positions[k], &roi, &draw, &bytes));
                    CHECK(bytes > 0 && bytes < 80 * 1024);
                    esp_vision_libs_context_config_t config = limits(bytes);
                    esp_vision_libs_context_t context = NULL;
                    OK(esp_vision_libs_context_create(&config, &context));
                    memset(output, 0, sizeof(output));
                    OK(esp_vision_libs_draw_image(context, &destination, &operand, positions[k], &roi, &draw));
                    hash_all = (hash_all ^ hash(output, sizeof(output))) * 16777619U;
                    OK(esp_vision_libs_context_destroy(&context));
                }
            }
        }
    }
    // Compare the complete 72-case sequence, with packed and padded sources, to 9b172035.
    CHECK(hash_all == 0x4895feabU);
    CHECK(test_port_blocks() == 0);
    return 0;
}

int main(void)
{
    test_port_reset();
    CHECK(pixels() == 0);
    CHECK(indexed_draw_contract() == 0);
    CHECK(palette_strip_on_large_canvas() == 0);
    CHECK(eye_crop_rows() == 0);
    CHECK(failures() == 0);
    CHECK(layouts() == 0);
    CHECK(roi_commit() == 0);
    CHECK(bounded_workspace() == 0);
    CHECK(fill_and_shape_mask() == 0);
    CHECK(shape_mask_workspace() == 0);
    CHECK(clear_mask_without_workspace() == 0);
    CHECK(masked_draw_rows() == 0);
    CHECK(direct_composite_matches_imlib() == 0);
    CHECK(draw_packed_shapes_without_workspace() == 0);
    puts("VISION_LIBS_DRAW_BUFFERS_PASS");
    return 0;
}
