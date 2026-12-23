/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_contract.h"
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include "image_fixture_memory.h"
#include "esp_vision_libs/image/transform.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/math.h"
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/statistics.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Analytic fixtures deliberately use only the public ABI. This translation unit
 * is shared by the host runner and the independent ESP-IDF consumer. */
#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("S2_CONTRACT_FAIL %s:%d %s\n", __FILE__, __LINE__, #condition); \
        return 1; \
    } \
} while (0)
#define OK(expression) do { esp_vision_libs_status_t check_status = (expression); if (check_status != ESP_VISION_LIBS_OK) { printf("S2_STATUS %s:%d status=%d\n", __FILE__, __LINE__, (int)check_status); } CHECK(check_status == ESP_VISION_LIBS_OK); } while (0)

static esp_vision_libs_context_config_t context_configuration(void)
{
    esp_vision_libs_context_config_t config = {0};
    config.workspace_internal_bytes = 65536;
    config.persistent_internal_limit = 131072;
    config.total_peak_internal_limit = 262144;
    s2_image_fixture_memory(&config);
    return config;
}

static esp_vision_libs_transform_config_t identity_transform(void)
{
    esp_vision_libs_transform_config_t config = {0};
    config.x_scale = config.y_scale = 1.0f;
    config.interpolation = ESP_VISION_LIBS_NEAREST;
    config.black_background = true;
    config.aspect = ESP_VISION_LIBS_ASPECT_EXPLICIT;
    config.rgb_channel = -1;
    config.alpha = 255;
    return config;
}

static int pixels_and_layout(void)
{
    /* Two GRAY1 rows, width 33: eight active bytes per row, four padding
     * bytes only between rows. Last-row trailing padding is not required. */
    uint8_t binary[24];
    memset(binary, 0xa5, sizeof(binary));
    memset(binary, 0, 8);
    memset(binary + 12, 0, 8);
    esp_vision_libs_image_buffer_t target = {binary, 20, 33, 2, 12, ESP_VISION_LIBS_GRAY1};
    esp_vision_libs_image_view_t source = {binary, 20, 33, 2, 12, ESP_VISION_LIBS_GRAY1};
    OK(esp_vision_libs_image_set_pixel(&target, 0, 0, 1));
    OK(esp_vision_libs_image_set_pixel(&target, 31, 0, 1));
    OK(esp_vision_libs_image_set_pixel(&target, 32, 1, 1));
    CHECK(binary[0] == 1 && binary[3] == 128 && binary[16] == 1);
    for (size_t i = 8; i < 12; ++i) {
        CHECK(binary[i] == 0xa5 && binary[i + 12] == 0xa5);
    }
    esp_vision_libs_pixel_t pixel = {0};
    OK(esp_vision_libs_image_get_pixel(&source, 31, 0, &pixel));
    CHECK(pixel.native_value == 1);
    OK(esp_vision_libs_image_get_pixel(&source, 32, 0, &pixel));
    CHECK(pixel.native_value == 0);
    CHECK(esp_vision_libs_image_get_pixel(&source, 33, 0, &pixel) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(esp_vision_libs_image_set_pixel(&target, -1, 0, 1) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    source.size_bytes = 19;
    CHECK(esp_vision_libs_image_get_pixel(&source, 32, 1, &pixel) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    source.size_bytes = 20;
    source.stride_bytes = SIZE_MAX;
    CHECK(esp_vision_libs_image_get_pixel(&source, 0, 0, &pixel) == ESP_VISION_LIBS_INVALID_ARGUMENT);

    uint8_t rgb565[] = {0x00, 0xf8, 0xe0, 0x07, 0x1f, 0x00};
    source = (esp_vision_libs_image_view_t) {
        rgb565, 6, 3, 1, 6, ESP_VISION_LIBS_RGB565_LE
    };
    const uint32_t expected[] = {0xf800, 0x07e0, 0x001f};
    for (int i = 0; i < 3; ++i) {
        OK(esp_vision_libs_image_get_pixel(&source, i, 0, &pixel));
        CHECK(pixel.native_value == expected[i]);
        CHECK(pixel.rgb_valid);
        CHECK(pixel.rgb.r == (i == 0 ? 255 : 0));
        CHECK(pixel.rgb.g == (i == 1 ? 255 : 0));
        CHECK(pixel.rgb.b == (i == 2 ? 255 : 0));
    }
    return 0;
}

static int colors_and_phases(esp_vision_libs_context_t context)
{
    const esp_vision_libs_color_value_t original = {ESP_VISION_LIBS_COLOR_RGB, {17, 129, 250}};
    esp_vision_libs_color_value_t converted = {0};
    OK(esp_vision_libs_color_convert(&original, ESP_VISION_LIBS_COLOR_GRAY, &converted));
    CHECK(converted.space == ESP_VISION_LIBS_COLOR_GRAY && converted.channels[0] == 110);
    CHECK(converted.channels[1] == 0 && converted.channels[2] == 0);
    OK(esp_vision_libs_color_convert(&original, ESP_VISION_LIBS_COLOR_YUV, &converted));
    CHECK(converted.channels[0] == 110 && converted.channels[1] == 81 && converted.channels[2] == -67);
    const esp_vision_libs_color_value_t gray = {ESP_VISION_LIBS_COLOR_GRAY, {123, 0, 0}};
    OK(esp_vision_libs_color_convert(&gray, ESP_VISION_LIBS_COLOR_RGB, &converted));
    CHECK(converted.channels[0] == 123 && converted.channels[1] == 121 && converted.channels[2] == 123);

    /* The final odd pixel takes its own first chroma and the preceding pair's other
     * chroma. Explicit expected colors also catch swapped phase mappings. */
    const uint8_t yuv[] = {100, 160, 110, 96, 120, 200};
#ifdef CONFIG_ESP_VISION_LIBS_LEGACY_YUV422_CHROMA
    const esp_vision_libs_color_t expected[] = {{148, 89, 41}, {156, 97, 49}, {222, 81, 57}};
#else
    const esp_vision_libs_color_t expected[] = {{49, 113, 156}, {66, 121, 165}, {74, 117, 247}};
#endif
    esp_vision_libs_image_view_t view = {yuv, 6, 3, 1, 6, ESP_VISION_LIBS_YUYV422};
    for (int x = 0; x < 3; ++x) {
        esp_vision_libs_pixel_t pixel = {0};
        OK(esp_vision_libs_image_get_pixel(&view, x, 0, &pixel));
        CHECK(pixel.rgb_valid);
        CHECK(pixel.rgb.r == expected[x].r && pixel.rgb.g == expected[x].g && pixel.rgb.b == expected[x].b);
    }
    const uint8_t one[] = {123, 200};
    view = (esp_vision_libs_image_view_t) {
        one, 2, 1, 1, 2, ESP_VISION_LIBS_YUYV422
    };
    esp_vision_libs_pixel_t pixel = {0};
    OK(esp_vision_libs_image_get_pixel(&view, 0, 0, &pixel));
    CHECK(pixel.rgb.r == 123 && pixel.rgb.g == 121 && pixel.rgb.b == 123);
    uint8_t cropped_yuv[4] = {0};
    view = (esp_vision_libs_image_view_t) {
        yuv, 6, 3, 1, 6, ESP_VISION_LIBS_YUYV422
    };
    const esp_vision_libs_rect_t roi_yuv = {1, 0, 2, 1};
    esp_vision_libs_image_buffer_t destination = {cropped_yuv, 4, 2, 1, 4, ESP_VISION_LIBS_YVYU422};
    OK(esp_vision_libs_image_crop(context, &view, &roi_yuv, &destination));
    CHECK(memcmp(cropped_yuv, yuv + 2, 4) == 0);
    const esp_vision_libs_transform_config_t raw_transform = identity_transform();
    memset(cropped_yuv, 0, sizeof(cropped_yuv));
    OK(esp_vision_libs_image_transform(NULL, &view, &roi_yuv, &raw_transform, &destination));
    CHECK(memcmp(cropped_yuv, yuv + 2, 4) == 0);
    destination.format = ESP_VISION_LIBS_YUYV422;
    CHECK(esp_vision_libs_image_crop(context, &view, &roi_yuv, &destination) == ESP_VISION_LIBS_INVALID_ARGUMENT);

    const uint8_t cfa[9] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    uint8_t cropped[4];
    for (int phase = 0; phase < 4; ++phase) {
        view = (esp_vision_libs_image_view_t) {
            cfa, 9, 3, 3, 3, (esp_vision_libs_pixel_format_t)(ESP_VISION_LIBS_BAYER_BGGR8 + phase)
        };
        OK(esp_vision_libs_image_get_pixel(&view, 1, 1, &pixel));
        CHECK(pixel.native_value == 5 && !pixel.rgb_valid);
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 2; ++x) {
                const esp_vision_libs_rect_t roi = {x, y, 2, 2};
                const int shifted = phase ^ x ^ (y << 1);
                destination = (esp_vision_libs_image_buffer_t) {
                    cropped, 4, 2, 2, 2, (esp_vision_libs_pixel_format_t)(ESP_VISION_LIBS_BAYER_BGGR8 + shifted)
                };
                OK(esp_vision_libs_image_crop(context, &view, &roi, &destination));
                CHECK(cropped[0] == cfa[y * 3 + x] && cropped[3] == cfa[(y + 1) * 3 + x + 1]);
                memset(cropped, 0, sizeof(cropped));
                OK(esp_vision_libs_image_transform(NULL, &view, &roi, &raw_transform, &destination));
                CHECK(cropped[0] == cfa[y * 3 + x] && cropped[3] == cfa[(y + 1) * 3 + x + 1]);
            }
        }
    }
    return 0;
}

static int bayer_rgb565_roi(esp_vision_libs_context_t context)
{
    uint8_t raw[7 * 11];
    for (size_t i = 0; i < sizeof(raw); ++i) {
        raw[i] = (uint8_t)((i * 37) ^ (i >> 2) ^ (i / 7 * 23));
    }
    const esp_vision_libs_rect_t regions[] = {
        {0, 0, 7, 11}, {0, 1, 7, 10}, {3, 5, 3, 5}, {1, 1, 6, 10}, {6, 10, 1, 1},
        {5, 8, 2, 3}, {2, 4, 1, 1}, {0, 10, 7, 1}, {1, 0, 5, 11}, {0, 0, 2, 3},
    };
    const esp_vision_libs_transform_config_t transform = identity_transform();
    for (int phase = 0; phase < 4; ++phase) {
        const esp_vision_libs_image_view_t source = {
            raw, sizeof(raw), 7, 11, 7, ESP_VISION_LIBS_BAYER_BGGR8 + phase,
        };
        for (size_t i = 0; i < sizeof(regions) / sizeof(regions[0]); ++i) {
            const esp_vision_libs_rect_t *roi = &regions[i];
            _Alignas(uint16_t) uint8_t direct[16 * 11], staged[1 + sizeof(direct)];
            memset(direct, 0xa5, sizeof(direct));
            memset(staged, 0xa5, sizeof(staged));
            // An odd output address selects the generic staged transform.
            esp_vision_libs_image_buffer_t out = {staged + 1, sizeof(direct), roi->width, roi->height, 16, ESP_VISION_LIBS_RGB565_LE};
            OK(esp_vision_libs_image_transform(NULL, &source, roi, &transform, &out));
            out.data = direct;
            OK(esp_vision_libs_image_transform(NULL, &source, roi, &transform, &out));
            CHECK(!memcmp(direct, staged + 1, sizeof(direct)));
            OK(esp_vision_libs_image_convert(context, &source, roi, &out));
            CHECK(!memcmp(direct, staged + 1, sizeof(direct)));
            out.capacity_bytes = 1;
            CHECK(esp_vision_libs_image_transform(NULL, &source, roi, &transform, &out) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
            CHECK(!memcmp(direct, staged + 1, sizeof(direct)));
        }
    }
    const uint8_t white = 255;
    uint16_t doubled[4] = {0};
    const esp_vision_libs_image_view_t one_pixel = {&white, 1, 1, 1, 1, ESP_VISION_LIBS_BAYER_BGGR8};
    esp_vision_libs_image_buffer_t white_out = {doubled, sizeof(doubled), 2, 2, 4, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_resize_config_t nearest = {.interpolation = ESP_VISION_LIBS_NEAREST};
    OK(esp_vision_libs_image_resize(context, &one_pixel, NULL, &nearest, &white_out));
    // Preserve the original demosaicer's edge replication for a 1x1 source.
    for (size_t pixel = 0; pixel < sizeof(doubled) / sizeof(doubled[0]); ++pixel) {
        CHECK(doubled[pixel] == 0x7bef);
    }
    return 0;
}

static int copy_crop_resize(esp_vision_libs_context_t context)
{
    const uint8_t original[8] = {10, 20, 30, 0xa5, 0xa5, 40, 50, 60};
    uint8_t pixels[8], output[12];
    memcpy(pixels, original, sizeof(pixels));
    memset(output, 0x6d, sizeof(output));
    esp_vision_libs_image_view_t source = {pixels, 8, 3, 2, 5, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t destination = {output, 9, 3, 2, 6, ESP_VISION_LIBS_GRAY8};
    OK(esp_vision_libs_image_copy(context, &source, &destination));
    CHECK(memcmp(output, original, 3) == 0 && memcmp(output + 6, original + 5, 3) == 0);
    CHECK(output[3] == 0x6d && output[4] == 0x6d && output[5] == 0x6d && output[9] == 0x6d);
    destination = (esp_vision_libs_image_buffer_t) {
        pixels, 8, 3, 2, 5, ESP_VISION_LIBS_GRAY8
    };
    OK(esp_vision_libs_image_copy(context, &source, &destination));
    CHECK(memcmp(pixels, original, 8) == 0);
    destination.data = pixels + 1;
    destination.capacity_bytes = 7;
    CHECK(esp_vision_libs_image_copy(context, &source, &destination) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(memcmp(pixels, original, 8) == 0);
    esp_vision_libs_rect_t roi = {1, 0, 2, 2};
    destination = (esp_vision_libs_image_buffer_t) {
        output, 5, 2, 2, 3, ESP_VISION_LIBS_GRAY8
    };
    memset(output, 0x6d, sizeof(output));
    OK(esp_vision_libs_image_crop(context, &source, &roi, &destination));
    CHECK(output[0] == 20 && output[1] == 30 && output[3] == 50 && output[4] == 60);
    CHECK(output[2] == 0x6d && output[5] == 0x6d);
    roi.x = 2;
    CHECK(esp_vision_libs_image_crop(context, &source, &roi, &destination) == ESP_VISION_LIBS_INVALID_ARGUMENT);

    enum { bit_width = 41, stride = 10, rows = 3 };
    uint8_t bits[(rows - 1) * stride + 8], packed[2 * stride], expected[sizeof(packed)];
    for (size_t i = 0; i < sizeof(bits); ++i) {
        bits[i] = (uint8_t)(19 + 79 * i);
    }
    source = (esp_vision_libs_image_view_t) {
        bits, sizeof(bits), bit_width, rows, stride, ESP_VISION_LIBS_GRAY1
    };
    for (int x0 = 0; x0 < bit_width; ++x0) {
        for (int width = 1; width <= bit_width - x0; ++width) {
            roi = (esp_vision_libs_rect_t) {
                x0, 1, width, 2
            };
            destination = (esp_vision_libs_image_buffer_t) {
                packed, sizeof(packed), width, 2, stride, ESP_VISION_LIBS_GRAY1
            };
            memset(packed, 0xa5, sizeof(packed));
            memset(expected, 0xa5, sizeof(expected));
            for (int y = 0; y < 2; ++y) {
                for (int x = 0; x < width; ++x) {
                    const unsigned bit = (bits[(y + 1) * stride + (x0 + x) / 8] >> ((x0 + x) % 8)) & 1;
                    uint8_t *byte = expected + y * stride + x / 8;
                    const unsigned mask = 1U << (x % 8);
                    *byte = (*byte & ~mask) | (bit << (x % 8));
                }
            }
            OK(esp_vision_libs_image_crop(context, &source, &roi, &destination));
            CHECK(memcmp(packed, expected, sizeof(packed)) == 0);
        }
    }
    return 0;
}

static int nearest_resize(esp_vision_libs_context_t context)
{
    const uint8_t small[] = {0, 60, 120, 240};
    uint8_t enlarged[16];
    esp_vision_libs_image_view_t source = {small, 4, 2, 2, 2, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t destination = {enlarged, 16, 4, 4, 4, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_resize_config_t resize = {ESP_VISION_LIBS_NEAREST};
    OK(esp_vision_libs_image_resize(context, &source, NULL, &resize, &destination));
    const uint8_t expected[16] = {0, 0, 60, 60, 0, 0, 60, 60, 120, 120, 240, 240, 120, 120, 240, 240};
    CHECK(memcmp(enlarged, expected, sizeof(expected)) == 0);
    const uint8_t row[] = {10, 20, 30, 40, 50, 60, 70};
    uint8_t wide[31] = {0};
    source = (esp_vision_libs_image_view_t) {
        row, sizeof(row), 7, 1, 7, ESP_VISION_LIBS_GRAY8
    };
    destination = (esp_vision_libs_image_buffer_t) {
        wide, sizeof(wide), 31, 1, 31, ESP_VISION_LIBS_GRAY8
    };
    OK(esp_vision_libs_image_resize(context, &source, NULL, &resize, &destination));
    const uint8_t expected_wide[] = {
        10, 10, 10, 10, 10, 20, 20, 20, 20, 30, 30, 30, 30, 30, 40, 40,
        40, 40, 50, 50, 50, 50, 50, 60, 60, 60, 60, 70, 70, 70, 70,
    };
    CHECK(memcmp(wide, expected_wide, sizeof(wide)) == 0);
    uint8_t wide_rgb[31 * 3] = {0};
    destination = (esp_vision_libs_image_buffer_t) {
        wide_rgb, sizeof(wide_rgb), 31, 1, 31 * 3, ESP_VISION_LIBS_RGB888
    };
    OK(esp_vision_libs_image_resize(context, &source, NULL, &resize, &destination));
    for (size_t i = 0; i < sizeof(wide); ++i) {
        CHECK(wide_rgb[i * 3] == expected_wide[i] && wide_rgb[i * 3 + 1] == expected_wide[i] &&
              wide_rgb[i * 3 + 2] == expected_wide[i]);
    }
    const uint8_t rgb565_row[] = {1, 0, 2, 0, 3, 0, 4, 0, 5, 0, 6, 0, 7, 0};
    uint8_t rgb565_wide[31 * 2] = {0};
    source = (esp_vision_libs_image_view_t) {
        rgb565_row, sizeof(rgb565_row), 7, 1, 14, ESP_VISION_LIBS_RGB565_LE
    };
    destination = (esp_vision_libs_image_buffer_t) {
        rgb565_wide, sizeof(rgb565_wide), 31, 1, 62, ESP_VISION_LIBS_RGB565_LE
    };
    OK(esp_vision_libs_image_resize(context, &source, NULL, &resize, &destination));
    for (size_t i = 0; i < sizeof(wide); ++i) {
        CHECK(rgb565_wide[i * 2] == expected_wide[i] / 10 && rgb565_wide[i * 2 + 1] == 0);
    }
    const uint8_t area_gray[] = {0, 40, 100, 140, 20, 60, 120, 160, 80, 100, 140, 180, 120, 140, 180, 220};
    uint8_t area_gray_out[9] = {0};
    source = (esp_vision_libs_image_view_t) {
        area_gray, sizeof(area_gray), 4, 4, 4, ESP_VISION_LIBS_GRAY8
    };
    destination = (esp_vision_libs_image_buffer_t) {
        area_gray_out, sizeof(area_gray_out), 3, 3, 3, ESP_VISION_LIBS_GRAY8
    };
    const esp_vision_libs_resize_config_t area_resize = {ESP_VISION_LIBS_AREA};
    OK(esp_vision_libs_image_resize(context, &source, NULL, &area_resize, &destination));
    const uint8_t area_gray_expected[] = {14, 67, 120, 51, 94, 142, 102, 133, 178};
    CHECK(memcmp(area_gray_out, area_gray_expected, sizeof(area_gray_out)) == 0);
    uint8_t area_clipped[6] = {0};
    esp_vision_libs_image_buffer_t area_canvas = {area_clipped, sizeof(area_clipped), 2, 3, 2, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_operand_t area_operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &source};
    esp_vision_libs_transform_config_t area_transform = identity_transform();
    area_transform.x_scale = area_transform.y_scale = 0.75f;
    area_transform.interpolation = ESP_VISION_LIBS_AREA;
    area_transform.black_background = false;
    OK(esp_vision_libs_draw_image(context, &area_canvas, &area_operand,
    (esp_vision_libs_point_t) {
        -1, 0
    }, NULL, &area_transform));
    const uint8_t clipped_area_expected[] = {67, 120, 94, 142, 133, 178};
    CHECK(memcmp(area_clipped, clipped_area_expected, sizeof(area_clipped)) == 0);
    area_transform.mirror_x = true;
    OK(esp_vision_libs_draw_image(context, &area_canvas, &area_operand,
    (esp_vision_libs_point_t) {
        -1, 0
    }, NULL, &area_transform));
    const uint8_t mirrored_area_expected[] = {67, 14, 94, 51, 133, 102};
    CHECK(memcmp(area_clipped, mirrored_area_expected, sizeof(area_clipped)) == 0);
    uint16_t area_rgb[16], area_rgb_out[9] = {0};
    for (unsigned y = 0; y < 4; ++y) {
        for (unsigned x = 0; x < 4; ++x) {
            area_rgb[y * 4 + x] = (uint16_t)(((x * 10) << 11) | ((y * 20) << 5) | ((x + y) * 3));
        }
    }
    source = (esp_vision_libs_image_view_t) {
        area_rgb, sizeof(area_rgb), 4, 4, 8, ESP_VISION_LIBS_RGB565_LE
    };
    destination = (esp_vision_libs_image_buffer_t) {
        area_rgb_out, sizeof(area_rgb_out), 3, 3, 6, ESP_VISION_LIBS_RGB565_LE
    };
    OK(esp_vision_libs_image_resize(context, &source, NULL, &area_resize, &destination));
    const uint16_t area_rgb_expected[] = {0x18a2, 0x70a5, 0xc8a8, 0x1b65, 0x7368, 0xcb6c, 0x1e28, 0x762c, 0xce2f};
    CHECK(memcmp(area_rgb_out, area_rgb_expected, sizeof(area_rgb_out)) == 0);
    const uint32_t area_binary[] = {0xau, 0x3u, 0x6u, 0xdu};
    uint32_t area_binary_out[3] = {0};
    source = (esp_vision_libs_image_view_t) {
        area_binary, sizeof(area_binary), 4, 4, 4, ESP_VISION_LIBS_GRAY1
    };
    destination = (esp_vision_libs_image_buffer_t) {
        area_binary_out, sizeof(area_binary_out), 3, 3, 4, ESP_VISION_LIBS_GRAY1
    };
    OK(esp_vision_libs_image_resize(context, &source, NULL, &area_resize, &destination));
    CHECK(area_binary_out[0] == 7 && area_binary_out[1] == 3 && area_binary_out[2] == 7);
    return 0;
}

static int padded_gray_rgb565_conversion(void)
{
    enum { width = 260, height = 4, src_stride = 262, roi_width = 257, roi_height = 3, dst_stride = 520 };
    _Alignas(4) uint8_t input[src_stride * height + 1], output[dst_stride * roi_height + 2];
    const struct {
        unsigned left;
        unsigned source_offset;
        unsigned destination_offset;
    } layouts[] = {{2, 0, 0}, {3, 0, 0}, {2, 1, 0}, {2, 0, 1}};

    for (size_t i = 0; i < sizeof(input); ++i) {
        input[i] = (uint8_t)(i * 37 + 251);
    }
    const esp_vision_libs_transform_config_t transform = identity_transform();
    for (size_t i = 0; i < sizeof(layouts) / sizeof(layouts[0]); ++i) {
        const unsigned left = layouts[i].left, src_offset = layouts[i].source_offset;
        const unsigned dst_offset = layouts[i].destination_offset;
        const esp_vision_libs_image_view_t source = {
            input + src_offset, sizeof(input) - src_offset, width, height, src_stride, ESP_VISION_LIBS_GRAY8,
        };
        const esp_vision_libs_rect_t roi = {left, 1, roi_width, roi_height};
        esp_vision_libs_image_buffer_t result = {
            output + dst_offset, sizeof(output) - dst_offset, roi_width, roi_height, dst_stride, ESP_VISION_LIBS_RGB565_LE,
        };
        memset(output, 0xa5, sizeof(output));
        OK(esp_vision_libs_image_transform(NULL, &source, &roi, &transform, &result));
        for (unsigned y = 0; y < roi_height; ++y) {
            const uint8_t *in = input + src_offset + (y + 1) * src_stride + left;
            const uint8_t *out = output + dst_offset + y * dst_stride;
            for (unsigned x = 0; x < roi_width; ++x) {
                const unsigned gray = in[x];
                const unsigned packed = ((gray >> 3) << 11) | ((gray >> 2) << 5) | (gray >> 3);
                CHECK(out[x * 2] == (packed & 255) && out[x * 2 + 1] == packed >> 8);
            }
            for (unsigned x = roi_width * 2; x < dst_stride; ++x) {
                CHECK(out[x] == 0xa5);
            }
        }
        CHECK(!dst_offset || output[0] == 0xa5);
        CHECK(output[dst_offset + dst_stride * roi_height] == 0xa5);
    }
    return 0;
}

static int packed_color_conversion(esp_vision_libs_context_t context)
{
    _Alignas(16) uint8_t gray[260], rgb565[520];
    for (unsigned offset = 0; offset <= 1; ++offset) {
        for (unsigned x = 0; x < 257; ++x) {
            gray[offset + x] = (uint8_t)x;
        }
        memset(rgb565, 0xa5, sizeof(rgb565));
        esp_vision_libs_image_view_t source = {gray + offset, 257, 257, 1, 257, ESP_VISION_LIBS_GRAY8};
        esp_vision_libs_image_buffer_t output = {rgb565 + offset, 514, 257, 1, 514, ESP_VISION_LIBS_RGB565_LE};
        OK(esp_vision_libs_image_convert(context, &source, NULL, &output));
        for (unsigned x = 0; x < 257; ++x) {
            const unsigned p = (uint8_t)x;
            const unsigned packed = ((p >> 3) << 11) | ((p >> 2) << 5) | (p >> 3);
            CHECK(rgb565[offset + x * 2] == (packed & 255));
            CHECK(rgb565[offset + x * 2 + 1] == (packed >> 8));
        }
        CHECK(rgb565[offset + 514] == 0xa5);
        CHECK(!offset || rgb565[0] == 0xa5);
    }

    for (unsigned offset = 0; offset <= 1; ++offset) {
        const esp_vision_libs_image_view_t source = {rgb565 + offset, 514, 257, 1, 514, ESP_VISION_LIBS_RGB565_LE};
        esp_vision_libs_image_buffer_t output = {gray + offset, 257, 257, 1, 257, ESP_VISION_LIBS_GRAY8};
        gray[0] = gray[offset + 257] = 0xa5;
        for (unsigned hi = 0; hi < 256; ++hi) {
            for (unsigned x = 0; x < 257; ++x) {
                rgb565[offset + x * 2] = (uint8_t)x;
                rgb565[offset + x * 2 + 1] = hi;
            }
            OK(esp_vision_libs_image_convert(context, &source, NULL, &output));
            for (unsigned x = 0; x < 257; ++x) {
                const unsigned packed = (hi << 8) | (uint8_t)x;
                const unsigned r = packed >> 11, g = (packed >> 5) & 63, b = packed & 31;
                const unsigned luma = 38 * (r * 8 + r / 4) + 75 * (g * 4 + g / 16) + 15 * (b * 8 + b / 4);
                CHECK(gray[offset + x] == (luma >> 7));
            }
        }
        CHECK(gray[offset + 257] == 0xa5);
        CHECK(!offset || gray[0] == 0xa5);
    }
    return 0;
}

static int interpolated_gray_transform(esp_vision_libs_context_t context)
{
    uint8_t input[9 * 8], saved[sizeof(input)], output[12 * 9], fallback[sizeof(output)], crop[sizeof(input)];
    for (size_t i = 0; i < sizeof(input); ++i) {
        input[i] = (uint8_t)(i * 59 + ((i / 9) & 1) * 131);
    }
    memcpy(saved, input, sizeof(input));
    const esp_vision_libs_image_view_t source = {input, sizeof(input), 8, 8, 9, ESP_VISION_LIBS_GRAY8};
    const struct {
        esp_vision_libs_rect_t roi;
        uint32_t width, height;
    } cases[] = {
        {{1, 1, 6, 4}, 3, 2}, // Exact half scale, first cubic tap at the upper image edge.
        {{1, 2, 6, 4}, 9, 5}, // Displaced cubic crop with differing pixels above the ROI.
        {{0, 0, 7, 5}, 3, 2}, // Odd source dimensions and non-integral fixed-point increments.
        {{1, 1, 3, 4}, 6, 8}, // Cubic falls back to bilinear.
        {{1, 1, 1, 4}, 2, 8}, // Bilinear and cubic fall back to nearest.
        {{1, 0, 6, 4}, 6, 4}, // Unity scale keeps every pixel.
        {{1, 0, 7, 6}, 7, 4}, // Only one dimension is scaled.
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const esp_vision_libs_rect_t *roi = &cases[i].roi;
        const unsigned width = cases[i].width, height = cases[i].height;
        const unsigned stride = width + 2;
        esp_vision_libs_image_buffer_t result = {output + 1, sizeof(output) - 1, width, height, stride, ESP_VISION_LIBS_GRAY8};
        const esp_vision_libs_image_view_t fallback_source = {fallback, sizeof(input), 8, 8, 9, ESP_VISION_LIBS_GRAY8};
        const esp_vision_libs_image_view_t crop_source = {
            crop, (size_t)roi->width * roi->height, roi->width, roi->height, roi->width, ESP_VISION_LIBS_GRAY8
        };
        for (int y = 0; y < roi->height; ++y) {
            memcpy(crop + y * roi->width, input + (roi->y + y) * 9 + roi->x, roi->width);
        }
        for (esp_vision_libs_interpolation_t method = ESP_VISION_LIBS_BILINEAR; method <= ESP_VISION_LIBS_BICUBIC; ++method) {
            esp_vision_libs_transform_config_t transform = identity_transform();
            transform.x_scale = (float)width / roi->width;
            transform.y_scale = (float)height / roi->height;
            transform.interpolation = method;
            const esp_vision_libs_resize_config_t resize = {method};
            memset(output, 0xa5, sizeof(output));
            OK(esp_vision_libs_image_resize(context, &source, roi, &resize, &result));

            /* Exact in-place transform selects the legacy sampler. A distinct, tight
             * crop also detects sampling outside the requested rectangle. */
            memcpy(fallback, input, sizeof(input));
            esp_vision_libs_image_buffer_t reference = {fallback, sizeof(fallback), width, height, stride, ESP_VISION_LIBS_GRAY8};
            OK(esp_vision_libs_image_transform(NULL, &fallback_source, roi, &transform, &reference));
            CHECK(output[0] == 0xa5);
            for (unsigned y = 0; y < height; ++y) {
                CHECK(memcmp(output + 1 + y * stride, fallback + y * stride, width) == 0);
                CHECK(output[1 + y * stride + width] == 0xa5 && output[2 + y * stride + width] == 0xa5);
            }

            reference.data = fallback + 1;
            reference.capacity_bytes = sizeof(fallback) - 1;
            memset(fallback, 0xa5, sizeof(fallback));
            OK(esp_vision_libs_image_transform(NULL, &crop_source, NULL, &transform, &reference));
            CHECK(memcmp(output, fallback, sizeof(output)) == 0);
        }
    }
    CHECK(memcmp(input, saved, sizeof(input)) == 0);
    return 0;
}

static int packed_transform_resampling(void)
{
    const esp_vision_libs_rect_t cases[] = {
        {0, 0, 9, 8}, {0, 0, 8, 6}, {1, 1, 7, 5}, {2, 2, 6, 5}, {1, 3, 7, 4}, {3, 2, 3, 3},
    };
    const struct {
        esp_vision_libs_interpolation_t interpolation;
        float scale;
    } methods[] = {
        {ESP_VISION_LIBS_AREA, 0.5f}, {ESP_VISION_LIBS_NEAREST, 0.67f}, {ESP_VISION_LIBS_NEAREST, 1.0f},
        {ESP_VISION_LIBS_BILINEAR, 0.5f}, {ESP_VISION_LIBS_BICUBIC, 0.5f},
    };
    for (unsigned bytes = 1; bytes <= 2; ++bytes) {
        const esp_vision_libs_pixel_format_t format = bytes == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE;
        for (unsigned offset = 0; offset <= 1; ++offset) {
            _Alignas(4) uint8_t input[172], output[172], fallback[144];
            uint8_t saved[sizeof(input)];
            const size_t stride = bytes == 1 && !offset ? 12 : 9 * bytes + offset * 3;
            for (size_t i = 0; i < sizeof(input); ++i) {
                input[i] = (uint8_t)(i * 91 + (i >> 2) * 13);
            }
            memcpy(saved, input, sizeof(input));
            const esp_vision_libs_image_view_t source = {input + offset, sizeof(input) - offset, 9, 8, stride, format};
            for (size_t n = 0; n < sizeof(cases) / sizeof(cases[0]); ++n) {
                const esp_vision_libs_rect_t *roi = &cases[n];
                const size_t crop_row = roi->width * bytes;
                const esp_vision_libs_image_view_t cropped = {
                    fallback, crop_row * roi->height, roi->width, roi->height, crop_row, format
                };
                for (size_t i = 0; i < sizeof(methods) / sizeof(methods[0]); ++i) {
                    esp_vision_libs_transform_config_t config = identity_transform();
                    config.x_scale = config.y_scale = methods[i].scale;
                    config.interpolation = methods[i].interpolation;
                    const uint32_t w = roi->width * config.x_scale, h = roi->height * config.y_scale;
                    const size_t row = w * bytes, output_stride = row + offset * 3;
                    esp_vision_libs_image_buffer_t result = {output + offset, sizeof(output) - offset, w, h, output_stride, format};
                    esp_vision_libs_image_buffer_t reference = {fallback, sizeof(fallback), w, h, row, format};
                    for (int y = 0; y < roi->height; ++y) {
                        memcpy(fallback + y * crop_row, input + offset + (roi->y + y) * stride + roi->x * bytes, crop_row);
                    }
                    memset(output, 0xa5, sizeof(output));
                    OK(esp_vision_libs_image_transform(NULL, &source, n == 0 ? NULL : roi, &config, &result));
                    // A crop at the origin with exact aliasing selects the independent legacy path.
                    OK(esp_vision_libs_image_transform(NULL, &cropped, NULL, &config, &reference));
                    CHECK(!offset || output[0] == 0xa5);
                    for (uint32_t y = 0; y < h; ++y) {
                        const uint8_t *actual = output + offset + y * output_stride;
                        CHECK(memcmp(actual, fallback + y * row, row) == 0);
                        for (size_t x = row; x < output_stride; ++x) {
                            CHECK(actual[x] == 0xa5);
                        }
                    }
                    CHECK(output[offset + h * output_stride] == 0xa5);
                }
            }
            CHECK(memcmp(input, saved, sizeof(input)) == 0);
        }
    }
    return 0;
}

static int rgb565_cubic_signed_intermediate(void)
{
    // The vertical sample through column 1 overshoots to R=35 and G=-8.
    const uint8_t pixels[] = {
        0, 0, 0xe0, 0x07, 0xe0, 0x07, 0, 0,
        0, 0, 0x00, 0xf8, 0xe0, 0x07, 0, 0,
        0, 0, 0x00, 0xf8, 0xe0, 0x07, 0, 0,
        0, 0, 0xe0, 0x07, 0xe0, 0x07, 0, 0,
    };
    uint8_t output[8] = {0};
    const esp_vision_libs_image_view_t source = {pixels, sizeof(pixels), 4, 4, 8, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_image_buffer_t result = {output, sizeof(output), 2, 2, 4, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_transform_config_t config = identity_transform();
    config.x_scale = config.y_scale = 0.5f;
    config.interpolation = ESP_VISION_LIBS_BICUBIC;
    OK(esp_vision_libs_image_transform(NULL, &source, NULL, &config, &result));
    // The horizontal pass yields R=20 and G=31 at the second column.
    CHECK(output[4] == 0x20 && output[5] == 0);
    CHECK(output[6] == 0xe0 && output[7] == 0xa3);
    return 0;
}

static int padded_yuv_conversion(esp_vision_libs_context_t context, size_t alignment_offset)
{
    const uint8_t pixels[] = {3, 17, 230, 195, 51, 155, 100, 5, 180, 233, 0xa5, 0xa5};
    _Alignas(4) uint8_t input[25] = {0};
    for (unsigned y = 0; y < 2; ++y) {
        memcpy(input + alignment_offset + y * sizeof(pixels), pixels, sizeof(pixels));
    }
    const uint8_t mask_data[10] = {255, 255, 255, 255, 255, 255, 255, 255, 255, 255};
    esp_vision_libs_image_view_t mask = {mask_data, sizeof(mask_data), 5, 2, 5, ESP_VISION_LIBS_GRAY8};
    for (unsigned phase = 0; phase < 2; ++phase) {
        for (unsigned width = 1; width <= 5; ++width) {
            const esp_vision_libs_image_view_t source = {
                input + alignment_offset, sizeof(input) - alignment_offset, width, 2, sizeof(pixels), ESP_VISION_LIBS_YUYV422 + phase,
            };
            mask.width = width;
            for (unsigned left = 0; left < width; ++left) {
                for (unsigned count = 1; count <= width - left; ++count) {
                    const esp_vision_libs_rect_t roi = {left, 0, count, 2};
                    for (unsigned bytes = 1; bytes <= 2; ++bytes) {
                        _Alignas(4) uint8_t output[25], reference[25];
                        memset(output, 0xa5, sizeof(output));
                        memset(reference, 0xa5, sizeof(reference));
                        esp_vision_libs_image_buffer_t dest = {
                            output + alignment_offset, sizeof(output) - alignment_offset, count, 2, 12,
                            bytes == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE,
                        };
                        esp_vision_libs_image_buffer_t expected = dest;
                        expected.data = reference + alignment_offset;
                        esp_vision_libs_transform_config_t config = identity_transform();
                        config.mask = &mask; // Force the existing renderer with a fully enabled mask.
                        OK(esp_vision_libs_image_transform(context, &source, &roi, &config, &expected));
                        OK(esp_vision_libs_image_convert(context, &source, &roi, &dest));
                        CHECK(memcmp(output, reference, sizeof(output)) == 0);
                    }
                }
            }
        }
    }
    return 0;
}

static int grayscale_palette(esp_vision_libs_context_t context)
{
    enum { width = 16, height = 16, count = width * height };
    uint16_t palette[count];
    uint8_t pixels[count], out[count * 3], expected[sizeof(out)], enabled[count];
    memset(enabled, 255, sizeof(enabled));
    const esp_vision_libs_image_view_t mask = {enabled, count, width, height, width, ESP_VISION_LIBS_GRAY8};
    for (unsigned i = 0; i < count; ++i) {
        palette[i] = (uint16_t)(i * 251 + 2047);
        pixels[i] = i;
    }
    const esp_vision_libs_image_view_t source = {pixels, count, width, height, width, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_colorize_config_t config = {palette, count};
    for (unsigned bytes = 2; bytes <= 3; ++bytes) {
        const esp_vision_libs_pixel_format_t format = bytes == 2 ? ESP_VISION_LIBS_RGB565_LE : ESP_VISION_LIBS_RGB888;
        esp_vision_libs_image_buffer_t dest = {out, sizeof(out), width, height, width * bytes, format};
        esp_vision_libs_image_buffer_t reference = dest;
        reference.data = expected;
        memset(out, 0xa5, sizeof(out));
        memset(expected, 0xa5, sizeof(expected));
        esp_vision_libs_transform_config_t transform = identity_transform();
        transform.color_palette = palette;
        transform.color_palette_count = count;
        transform.mask = &mask;
        OK(esp_vision_libs_image_transform(context, &source, NULL, &transform, &reference));
        OK(esp_vision_libs_image_colorize(context, &source, NULL, &config, &dest));
        CHECK(memcmp(out, expected, sizeof(out)) == 0);
        memset(out, 0xa5, sizeof(out));
        transform.mask = NULL;
        OK(esp_vision_libs_image_transform(NULL, &source, NULL, &transform, &dest));
        CHECK(memcmp(out, expected, sizeof(out)) == 0);
    }
    enum { bit_width = 39, bit_height = 4, bit_stride = 9, color_stride = 99 };
    uint8_t bitmap[bit_stride * bit_height];
    for (size_t i = 0; i < sizeof(bitmap); ++i) {
        bitmap[i] = (uint8_t)(39 + i * 121);
    }
    const esp_vision_libs_rect_t roi = {5, 1, 32, 2};
    const esp_vision_libs_image_view_t bits = {bitmap, sizeof(bitmap), bit_width, bit_height, bit_stride,
                                               ESP_VISION_LIBS_GRAY1
                                              };
    uint8_t guarded[2 * color_stride + 2], bitmap_expected[sizeof(guarded)];
    memset(guarded, 0xa5, sizeof(guarded));
    memset(bitmap_expected, 0xa5, sizeof(bitmap_expected));
    for (uint32_t y = 0; y < (uint32_t)roi.height; ++y) {
        for (uint32_t x = 0; x < (uint32_t)roi.width; ++x) {
            const uint32_t col = x + roi.x;
            const unsigned bit = (bitmap[(y + roi.y) * bit_stride + col / 8] >> (col % 8)) & 1;
            const uint16_t color = palette[bit * 255];
            bitmap_expected[1 + y * color_stride + 2 * x] = color;
            bitmap_expected[2 + y * color_stride + 2 * x] = color >> 8;
        }
    }
    esp_vision_libs_image_buffer_t bitmap_output = {guarded + 1, sizeof(guarded) - 2, roi.width, roi.height,
                                                    color_stride, ESP_VISION_LIBS_RGB565_LE
                                                   };
    esp_vision_libs_transform_config_t transform = identity_transform();
    transform.color_palette = palette;
    transform.color_palette_count = count;

    OK(esp_vision_libs_image_colorize(context, &bits, &roi, &config, &bitmap_output));
    CHECK(memcmp(guarded, bitmap_expected, sizeof(guarded)) == 0);
    memset(guarded, 0xa5, sizeof(guarded));
    OK(esp_vision_libs_image_transform(NULL, &bits, &roi, &transform, &bitmap_output));
    CHECK(memcmp(guarded, bitmap_expected, sizeof(guarded)) == 0);
    bitmap_output.capacity_bytes = color_stride;
    CHECK(esp_vision_libs_image_transform(NULL, &bits, &roi, &transform, &bitmap_output) ==
          ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(memcmp(guarded, bitmap_expected, sizeof(guarded)) == 0);
    return 0;
}

static int packed_orientation(esp_vision_libs_context_t context)
{
    enum { width = 23, height = 21, src_stride = 49, dst_stride = 53 };
    const esp_vision_libs_rect_t roi = {2, 3, 19, 17};
    uint8_t input[src_stride * height], out[dst_stride * width], expected[sizeof(out)];
    for (size_t i = 0; i < sizeof(input); ++i) {
        input[i] = (uint8_t)(i * 71 + (i >> 3));
    }
    for (unsigned bytes = 1; bytes <= 2; ++bytes) {
        const esp_vision_libs_pixel_format_t format = bytes == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE;
        const esp_vision_libs_image_view_t source = {input, sizeof(input), width, height, src_stride, format};
        for (unsigned orientation = 1; orientation < 8; ++orientation) {
            esp_vision_libs_transform_config_t config = identity_transform();
            config.mirror_x = (orientation & 1) != 0;
            config.mirror_y = (orientation & 2) != 0;
            config.transpose = (orientation & 4) != 0;
            const unsigned dw = config.transpose ? roi.height : roi.width;
            const unsigned dh = config.transpose ? roi.width : roi.height;
            esp_vision_libs_image_buffer_t result = {out, sizeof(out), dw, dh, dst_stride, format};
            memset(out, 0xa5, sizeof(out));
            memset(expected, 0xa5, sizeof(expected));
            for (unsigned y = 0; y < dh; ++y) {
                for (unsigned x = 0; x < dw; ++x) {
                    const unsigned sx = config.transpose ? y : x;
                    const unsigned sy = config.transpose ? x : y;
                    const unsigned col = roi.x + (config.mirror_x ? roi.width - 1 - sx : sx);
                    const unsigned row = roi.y + (config.mirror_y ? roi.height - 1 - sy : sy);
                    memcpy(expected + y * dst_stride + x * bytes, input + row * src_stride + col * bytes, bytes);
                }
            }
            OK(esp_vision_libs_image_transform(context, &source, &roi, &config, &result));
            CHECK(memcmp(out, expected, sizeof(out)) == 0);
        }
    }
    return 0;
}

static int conversion_and_transform(esp_vision_libs_context_t context)
{
    uint8_t gray[] = {0, 255};
    uint8_t rgb[6] = {0};
    esp_vision_libs_image_view_t source = {gray, 2, 2, 1, 2, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t destination = {rgb, 6, 2, 1, 6, ESP_VISION_LIBS_RGB888};
    OK(esp_vision_libs_image_convert(context, &source, NULL, &destination));
    const uint8_t expected[] = {0, 0, 0, 255, 255, 255};
    CHECK(memcmp(rgb, expected, 6) == 0);
    const uint8_t yuv[] = {123, 90};
    const esp_vision_libs_pixel_format_t formats[] = {ESP_VISION_LIBS_YUYV422, ESP_VISION_LIBS_YVYU422};
    const esp_vision_libs_resize_config_t nearest = {ESP_VISION_LIBS_NEAREST};
    for (size_t i = 0; i < sizeof(formats) / sizeof(formats[0]); ++i) {
        const esp_vision_libs_image_view_t single = {yuv, sizeof(yuv), 1, 1, 2, formats[i]};
        uint8_t guarded[] = {0xa5, 0, 0, 0, 0, 0x5a};
        esp_vision_libs_image_buffer_t grayscale = {guarded + 1, 1, 1, 1, 1, ESP_VISION_LIBS_GRAY8};
        OK(esp_vision_libs_image_convert(context, &single, NULL, &grayscale));
        CHECK(guarded[0] == 0xa5 && guarded[1] == 123 && guarded[5] == 0x5a);
        grayscale = (esp_vision_libs_image_buffer_t) {
            guarded + 1, 4, 2, 2, 2, ESP_VISION_LIBS_GRAY8
        };
        OK(esp_vision_libs_image_resize(context, &single, NULL, &nearest, &grayscale));
        CHECK(guarded[0] == 0xa5 && guarded[5] == 0x5a);
        CHECK(guarded[1] == 123 && guarded[2] == 123 && guarded[3] == 123 && guarded[4] == 123);
        esp_vision_libs_image_buffer_t color = {guarded + 1, 2, 1, 1, 2, ESP_VISION_LIBS_RGB565_LE};
        OK(esp_vision_libs_image_convert(context, &single, NULL, &color));
        CHECK(guarded[0] == 0xa5 && guarded[1] == 0xcf && guarded[2] == 0x7b && guarded[5] == 0x5a);
    }
    uint16_t palette[256] = {0};
    palette[0] = 0xf800;
    palette[255] = 0x001f;
    const esp_vision_libs_colorize_config_t colorize = {palette, 256};
    destination = (esp_vision_libs_image_buffer_t) {
        rgb, 4, 2, 1, 4, ESP_VISION_LIBS_RGB565_LE
    };
    OK(esp_vision_libs_image_colorize(context, &source, NULL, &colorize, &destination));
    const uint8_t colored[] = {0x00, 0xf8, 0x1f, 0x00};
    CHECK(memcmp(rgb, colored, 4) == 0);
    destination = (esp_vision_libs_image_buffer_t) {
        rgb, 6, 2, 1, 6, ESP_VISION_LIBS_RGB888
    };
    OK(esp_vision_libs_image_colorize(context, &source, NULL, &colorize, &destination));
    const uint8_t colored_rgb[] = {255, 0, 0, 0, 0, 255};
    CHECK(memcmp(rgb, colored_rgb, sizeof(colored_rgb)) == 0);
    const uint32_t binary[] = {2};
    const esp_vision_libs_image_view_t binary_source = {binary, sizeof(binary), 2, 1, 4, ESP_VISION_LIBS_GRAY1};
    OK(esp_vision_libs_image_colorize(context, &binary_source, NULL, &colorize, &destination));
    CHECK(memcmp(rgb, colored_rgb, sizeof(colored_rgb)) == 0);
    esp_vision_libs_colorize_config_t invalid = {palette, 255};
    uint8_t saved[sizeof(rgb)];
    memcpy(saved, rgb, sizeof(saved));
    CHECK(esp_vision_libs_image_colorize(context, &source, NULL, &invalid, &destination) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    invalid.palette_count = 257;
    CHECK(esp_vision_libs_image_colorize(context, &source, NULL, &invalid, &destination) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    invalid.palette_count = 256;
    invalid.palette = NULL;
    CHECK(esp_vision_libs_image_colorize(context, &source, NULL, &invalid, &destination) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    invalid.palette = (const uint16_t *)((const uint8_t *)palette + 1);
    CHECK(esp_vision_libs_image_colorize(context, &source, NULL, &invalid, &destination) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(memcmp(rgb, saved, sizeof(saved)) == 0);
    esp_vision_libs_image_buffer_t alias = {palette, sizeof(palette), 2, 1, 6, ESP_VISION_LIBS_RGB888};
    CHECK(esp_vision_libs_image_colorize(context, &source, NULL, &colorize, &alias) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    const uint8_t grid[] = {1, 2, 3, 4, 5, 6};
    uint8_t transformed[6] = {0};
    source = (esp_vision_libs_image_view_t) {
        grid, 6, 3, 2, 3, ESP_VISION_LIBS_GRAY8
    };
    destination = (esp_vision_libs_image_buffer_t) {
        transformed, 6, 2, 3, 2, ESP_VISION_LIBS_GRAY8
    };
    esp_vision_libs_transform_config_t transform = identity_transform();
    transform.transpose = true;
    OK(esp_vision_libs_image_transform(context, &source, NULL, &transform, &destination));
    const uint8_t transposed[] = {1, 4, 2, 5, 3, 6};
    CHECK(memcmp(transformed, transposed, 6) == 0);
    transform.transpose = false;
    transform.mirror_x = true;
    destination.width = 3;
    destination.height = 2;
    destination.stride_bytes = 3;
    OK(esp_vision_libs_image_transform(context, &source, NULL, &transform, &destination));
    const uint8_t mirrored[] = {3, 2, 1, 6, 5, 4};
    CHECK(memcmp(transformed, mirrored, 6) == 0);

    const uint8_t full[] = {
        0, 1, 2, 3, 4,
        10, 11, 12, 13, 14,
        20, 21, 22, 23, 24,
        30, 31, 32, 33, 34,
        40, 41, 42, 43, 44,
    };
    source = (esp_vision_libs_image_view_t) {
        full, sizeof(full), 5, 5, 5, ESP_VISION_LIBS_GRAY8
    };
    const esp_vision_libs_rect_t roi = {1, 2, 3, 2};
    destination = (esp_vision_libs_image_buffer_t) {
        transformed, sizeof(transformed), 2, 3, 2, ESP_VISION_LIBS_GRAY8
    };
    transform = identity_transform();
    transform.transpose = true;
    OK(esp_vision_libs_image_transform(context, &source, &roi, &transform, &destination));
    const uint8_t roi_transposed[] = {21, 31, 22, 32, 23, 33};
    CHECK(memcmp(transformed, roi_transposed, sizeof(transformed)) == 0);
    transform.mirror_x = true;
    OK(esp_vision_libs_image_transform(context, &source, &roi, &transform, &destination));
    const uint8_t roi_mirror_x[] = {23, 33, 22, 32, 21, 31};
    CHECK(memcmp(transformed, roi_mirror_x, sizeof(transformed)) == 0);
    transform.mirror_x = false;
    transform.mirror_y = true;
    OK(esp_vision_libs_image_transform(context, &source, &roi, &transform, &destination));
    const uint8_t roi_mirror_y[] = {31, 21, 32, 22, 33, 23};
    CHECK(memcmp(transformed, roi_mirror_y, sizeof(transformed)) == 0);
    uint8_t canvas[20];
    memset(canvas, 99, sizeof(canvas));
    esp_vision_libs_image_buffer_t target = {canvas, sizeof(canvas), 5, 4, 5, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_operand_t operand = {.kind = ESP_VISION_LIBS_OPERAND_IMAGE, .image = &source};
    transform.mirror_y = false;
    transform.black_background = false;
    OK(esp_vision_libs_draw_image(context, &target, &operand, (esp_vision_libs_point_t) {
        1, 0
    }, &roi, &transform));
    const uint8_t expected_canvas[] = {
        99, 21, 31, 99, 99,
        99, 22, 32, 99, 99,
        99, 23, 33, 99, 99,
        99, 99, 99, 99, 99,
    };
    CHECK(memcmp(canvas, expected_canvas, sizeof(canvas)) == 0);

    const uint8_t input_row[] = {1, 2, 3};
    uint8_t scaled_row[7] = {0};
    source = (esp_vision_libs_image_view_t) {
        input_row, sizeof(input_row), 3, 1, 3, ESP_VISION_LIBS_GRAY8
    };
    destination = (esp_vision_libs_image_buffer_t) {
        scaled_row, sizeof(scaled_row), 7, 1, 7, ESP_VISION_LIBS_GRAY8
    };
    transform = identity_transform();
    transform.x_scale = 7.0f / 3.0f;
    OK(esp_vision_libs_image_transform(context, &source, NULL, &transform, &destination));
    const uint8_t expected_scaled[] = {1, 1, 1, 2, 2, 3, 3};
    CHECK(memcmp(scaled_row, expected_scaled, sizeof(scaled_row)) == 0);

    uint8_t scaled_roi[12] = {0};
    source = (esp_vision_libs_image_view_t) {
        full, sizeof(full), 5, 5, 5, ESP_VISION_LIBS_GRAY8
    };
    destination = (esp_vision_libs_image_buffer_t) {
        scaled_roi, sizeof(scaled_roi), 4, 3, 4, ESP_VISION_LIBS_GRAY8
    };
    const esp_vision_libs_rect_t nonzero_roi = {1, 1, 3, 2};
    transform = identity_transform();
    transform.x_scale = 1.5f;
    transform.y_scale = 1.5f;
    OK(esp_vision_libs_image_transform(context, &source, &nonzero_roi, &transform, &destination));
    const uint8_t expected_roi[] = {11, 11, 12, 12, 11, 11, 12, 12, 21, 21, 22, 22};
    CHECK(memcmp(scaled_roi, expected_roi, sizeof(scaled_roi)) == 0);
    memset(scaled_roi, 0xcb, sizeof(scaled_roi));
    OK(esp_vision_libs_image_transform(NULL, &source, &nonzero_roi, &transform, &destination));
    CHECK(memcmp(scaled_roi, expected_roi, sizeof(scaled_roi)) == 0);

    uint8_t alias_pixels[sizeof(full)];
    memcpy(alias_pixels, full, sizeof(full));
    esp_vision_libs_image_view_t alias_source = source;
    alias_source.data = alias_pixels;
    esp_vision_libs_image_buffer_t alias_output = destination;
    alias_output.data = alias_pixels;
    alias_output.capacity_bytes = sizeof(alias_pixels);
    OK(esp_vision_libs_image_transform(NULL, &alias_source, &nonzero_roi, &transform, &alias_output));
    CHECK(memcmp(alias_pixels, expected_roi, sizeof(scaled_roi)) == 0);

    transform.mirror_x = true;
    OK(esp_vision_libs_image_transform(context, &source, &nonzero_roi, &transform, &destination));
    const uint8_t expected_roi_mirror[] = {12, 12, 11, 11, 12, 12, 11, 11, 22, 22, 21, 21};
    CHECK(memcmp(scaled_roi, expected_roi_mirror, sizeof(scaled_roi)) == 0);

    uint8_t clipped[10];
    memset(clipped, 99, sizeof(clipped));
    target = (esp_vision_libs_image_buffer_t) {
        clipped, sizeof(clipped), 5, 2, 5, ESP_VISION_LIBS_GRAY8
    };
    transform = identity_transform();
    transform.x_scale = 3;
    transform.black_background = false;
    OK(esp_vision_libs_draw_image(context, &target, &operand, (esp_vision_libs_point_t) {
        -3, 0
    }, &roi, &transform));
    const uint8_t clipped_expected[] = {22, 22, 22, 22, 23, 32, 32, 32, 32, 33};
    CHECK(memcmp(clipped, clipped_expected, sizeof(clipped)) == 0);

    uint8_t surrounded[25];
    memset(surrounded, 13, sizeof(surrounded));
    for (int y = 1; y < 3; ++y) {
        for (int x = 1; x < 4; ++x) {
            surrounded[y * 5 + x] = 77;
        }
    }
    source.data = surrounded;
    transform = identity_transform();
    transform.x_scale = transform.y_scale = 1.5f;
    transform.interpolation = ESP_VISION_LIBS_BILINEAR;
    OK(esp_vision_libs_image_transform(context, &source, &nonzero_roi, &transform, &destination));
    for (size_t i = 0; i < sizeof(scaled_roi); ++i) {
        CHECK(scaled_roi[i] == 77);
    }

    source.data = full;
    uint8_t mask_pixels[25] = {0};
    mask_pixels[1 * 5 + 1] = 1;
    mask_pixels[2 * 5 + 1] = 127;
    mask_pixels[1 * 5 + 2] = 128;
    mask_pixels[2 * 5 + 2] = 255;
    const esp_vision_libs_image_view_t source_mask = {mask_pixels, sizeof(mask_pixels), 5, 5, 5, ESP_VISION_LIBS_GRAY8};
    transform = identity_transform();
    transform.x_scale = transform.y_scale = 1.5f;
    transform.mask = &source_mask;
    OK(esp_vision_libs_image_transform(context, &source, &nonzero_roi, &transform, &destination));
    const uint8_t expected_masked[] = {0, 0, 12, 12, 0, 0, 12, 12, 0, 0, 22, 22};
    CHECK(memcmp(scaled_roi, expected_masked, sizeof(scaled_roi)) == 0);

    uint8_t transposed_scaled[8] = {0};
    destination = (esp_vision_libs_image_buffer_t) {
        transposed_scaled, sizeof(transposed_scaled), 2, 4, 2, ESP_VISION_LIBS_GRAY8
    };
    transform = identity_transform();
    transform.x_scale = 1.5f;
    transform.transpose = true;
    OK(esp_vision_libs_image_transform(context, &source, &roi, &transform, &destination));
    const uint8_t expected_transposed_scaled[] = {21, 31, 21, 31, 22, 32, 22, 32};
    CHECK(memcmp(transposed_scaled, expected_transposed_scaled, sizeof(transposed_scaled)) == 0);

    const uint8_t yuv_pairs[] = {10, 128, 20, 128, 30, 128, 40, 128};
    const esp_vision_libs_image_view_t yuv_source = {yuv_pairs, sizeof(yuv_pairs), 4, 1, 8, ESP_VISION_LIBS_YUYV422};
    const esp_vision_libs_rect_t yuv_roi = {1, 0, 2, 1};
    uint8_t yuv_scaled[4] = {0};
    destination = (esp_vision_libs_image_buffer_t) {
        yuv_scaled, sizeof(yuv_scaled), 4, 1, 4, ESP_VISION_LIBS_GRAY8
    };
    transform = identity_transform();
    transform.x_scale = 2;
    OK(esp_vision_libs_image_transform(context, &yuv_source, &yuv_roi, &transform, &destination));
    const uint8_t expected_yuv_scaled[] = {20, 20, 30, 30};
    CHECK(memcmp(yuv_scaled, expected_yuv_scaled, sizeof(yuv_scaled)) == 0);

    uint8_t colored_roi[24] = {0};
    uint16_t roi_palette[256] = {0};
    roi_palette[11] = 0xf800;
    roi_palette[12] = 0x07e0;
    roi_palette[21] = 0x001f;
    roi_palette[22] = 0xffff;
    destination = (esp_vision_libs_image_buffer_t) {
        colored_roi, sizeof(colored_roi), 4, 3, 8, ESP_VISION_LIBS_RGB565_LE
    };
    transform = identity_transform();
    transform.x_scale = transform.y_scale = 1.5f;
    transform.color_palette = roi_palette;
    transform.color_palette_count = 256;
    transform.apply_palette_first = true;
    OK(esp_vision_libs_image_transform(context, &source, &nonzero_roi, &transform, &destination));
    const uint8_t expected_colored_roi[] = {
        0x00, 0xf8, 0x00, 0xf8, 0xe0, 0x07, 0xe0, 0x07,
        0x00, 0xf8, 0x00, 0xf8, 0xe0, 0x07, 0xe0, 0x07,
        0x1f, 0x00, 0x1f, 0x00, 0xff, 0xff, 0xff, 0xff,
    };
    CHECK(memcmp(colored_roi, expected_colored_roi, sizeof(colored_roi)) == 0);

    return 0;
}

int vision_libs_s2_pixel_contract(void)
{
    esp_vision_libs_context_t context = NULL;
    esp_vision_libs_context_config_t config = context_configuration();
    OK(esp_vision_libs_context_create(&config, &context));
    int failed = pixels_and_layout() || colors_and_phases(context) || copy_crop_resize(context);
    if (esp_vision_libs_context_destroy(&context) != ESP_VISION_LIBS_OK) {
        failed = 1;
    }
    if (!failed) {
        puts("VISION_LIBS_S2_PIXEL_PASS");
    }
    return failed;
}

int vision_libs_s2_image_contract(void)
{
    esp_vision_libs_context_t context = NULL;
    esp_vision_libs_context_config_t config = context_configuration();
    OK(esp_vision_libs_context_create(&config, &context));
    int failed = pixels_and_layout() || colors_and_phases(context) || bayer_rgb565_roi(context) || copy_crop_resize(context) || nearest_resize(context) ||
                 packed_color_conversion(context) || padded_gray_rgb565_conversion() || interpolated_gray_transform(context) || packed_transform_resampling() ||
                 rgb565_cubic_signed_intermediate() ||
                 conversion_and_transform(context) || padded_yuv_conversion(context, 0) || padded_yuv_conversion(context, 1) ||
                 grayscale_palette(context) || packed_orientation(context);
    esp_vision_libs_memory_info_t memory = {0};
    if (esp_vision_libs_context_get_memory_info(context, &memory) != ESP_VISION_LIBS_OK || !memory.accounting_complete) {
        failed = 1;
    }
    if (esp_vision_libs_context_destroy(&context) != ESP_VISION_LIBS_OK) {
        failed = 1;
    }
    if (!failed) {
        puts("VISION_LIBS_S2_IMAGE_PASS");
    }
    return failed;
}

static int gaussian_direct_contract(esp_vision_libs_context_t reference)
{
    const int32_t weights[9] = {1, 2, 1, 2, 4, 2, 1, 2, 1};
    const unsigned shapes[][2] = {{1, 1}, {1, 5}, {9, 1}, {9, 5}};
    for (size_t shape = 0; shape < sizeof(shapes) / sizeof(shapes[0]); ++shape) {
        const unsigned width = shapes[shape][0], height = shapes[shape][1];
        const unsigned input_stride = width + 7, output_stride = width + 5;
        uint8_t input[80], expected[80], expected_in_place[80], output[80];
        for (size_t i = 0; i < sizeof(input); ++i) {
            input[i] = (uint8_t)(i * 71 + (i >> 2) * 29);
        }
        esp_vision_libs_image_view_t source = {input, sizeof(input), width, height, input_stride, ESP_VISION_LIBS_GRAY8};
        esp_vision_libs_image_buffer_t destination = {expected, sizeof(expected), width, height, output_stride, ESP_VISION_LIBS_GRAY8};
        esp_vision_libs_rect_t inner = {1, 1, (int32_t)width - 2, (int32_t)height - 2};
        for (unsigned mode = 0; mode < 8; ++mode) {
            const esp_vision_libs_gaussian_config_t gaussian = {
                .common = {.radius = 1, .threshold = (mode & 2) != 0, .invert = (mode & 4) != 0, .offset = -3},
                .unsharp = (mode & 1) != 0, .multiplier = 1.125f, .add = -2.25f,
            };
            int32_t kernel[9];
            memcpy(kernel, weights, sizeof(kernel));
            if (gaussian.unsharp) {
                kernel[4] -= 32;
            }
            const esp_vision_libs_convolve_config_t convolution = {
                gaussian.common, kernel, 9, gaussian.multiplier / (gaussian.unsharp ? -16.0f : 16.0f), gaussian.add,
            };
            const esp_vision_libs_rect_t *roi = mode & 4 && width > 2 && height > 2 ? &inner : NULL;
            size_t workspace = 0;
            OK(esp_vision_libs_image_gaussian_workspace(&source, &gaussian, &workspace));
            CHECK(workspace >= width * sizeof(uint16_t) && workspace <= width * sizeof(uint16_t) + 15);
            esp_vision_libs_context_config_t limits = context_configuration();
            limits.workspace_internal_bytes = workspace;
            limits.workspace_psram_bytes = 0;
            esp_vision_libs_context_t direct = NULL;
            OK(esp_vision_libs_context_create(&limits, &direct));

            memset(expected, 0xa5, sizeof(expected));
            destination.data = expected;
            destination.stride_bytes = output_stride;
            OK(esp_vision_libs_image_convolve(reference, &source, roi, &convolution, &destination));
            memset(output, 0xa5, sizeof(output));
            destination.data = output;
            OK(esp_vision_libs_image_gaussian(direct, &source, roi, &gaussian, &destination));
            CHECK(memcmp(output, expected, sizeof(output)) == 0);

            memcpy(expected_in_place, input, sizeof(input));
            for (unsigned y = 0; y < height; ++y) {
                memcpy(expected_in_place + y * input_stride, expected + y * output_stride, width);
            }
            memcpy(output, input, sizeof(input));
            destination.stride_bytes = input_stride;
            esp_vision_libs_image_view_t in_place = source;
            in_place.data = output;
            OK(esp_vision_libs_image_gaussian(direct, &in_place, roi, &gaussian, &destination));
            CHECK(memcmp(output, expected_in_place, sizeof(output)) == 0);
            OK(esp_vision_libs_context_destroy(&direct));

            limits.workspace_internal_bytes = 0;
            OK(esp_vision_libs_context_create(&limits, &direct));
            memcpy(output, input, sizeof(input));
            CHECK(esp_vision_libs_image_gaussian(direct, &in_place, roi, &gaussian, &destination) == ESP_VISION_LIBS_NO_MEMORY);
            CHECK(memcmp(output, input, sizeof(output)) == 0);
            OK(esp_vision_libs_context_destroy(&direct));
        }
    }
    return 0;
}

static esp_vision_libs_status_t run_convolution_filter(
    unsigned operation, esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_image_view_t *mask,
    esp_vision_libs_image_buffer_t *destination)
{
    const esp_vision_libs_filter_config_t common = {
        .radius = 1, .threshold = true, .offset = -3, .invert = true, .mask = mask
    };
    switch (operation) {
    case 0: {
        const int32_t kernel[] = {0, 1, 0, 1, -4, 1, 0, 1, 0};
        const esp_vision_libs_convolve_config_t config = {common, kernel, 9, 1.0f, 0.0f};
        return esp_vision_libs_image_convolve(context, source, roi, &config, destination);
    }
    case 1: {
        const esp_vision_libs_laplacian_config_t config = {common, true, 1.125f, -2.25f};
        return esp_vision_libs_image_laplacian(context, source, roi, &config, destination);
    }
    case 2: {
        const esp_vision_libs_bilateral_config_t config = {common, 0.1f, 1.0f};
        return esp_vision_libs_image_bilateral(context, source, roi, &config, destination);
    }
    default: {
        const esp_vision_libs_gaussian_config_t config = {common, true, 1.125f, -2.25f};
        return esp_vision_libs_image_gaussian(context, source, roi, &config, destination);
    }
    }
}

static int packed_convolution_filter_contract(esp_vision_libs_context_t reference)
{
    enum { WIDTH = 11, HEIGHT = 64, PADDED = WIDTH + 3 };
    uint8_t pixels[WIDTH * HEIGHT], expected[sizeof(pixels)], out[sizeof(pixels)];
    uint8_t padded[PADDED * HEIGHT], mask_pixels[HEIGHT * 4];
    for (size_t i = 0; i < sizeof(pixels); ++i) {
        pixels[i] = (uint8_t)((i * 37) ^ (i >> 5) ^ (i / WIDTH * 23));
    }
    const esp_vision_libs_image_view_t source = {pixels, sizeof(pixels), WIDTH, HEIGHT, WIDTH, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t in_place = {out, sizeof(out), WIDTH, HEIGHT, WIDTH, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t target = {expected, sizeof(expected), WIDTH, HEIGHT, WIDTH, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_rect_t full = {0, 0, WIDTH, HEIGHT};
    const esp_vision_libs_rect_t partial = {2, 3, WIDTH - 3, HEIGHT - 5};
    memset(mask_pixels, 0x5a, sizeof(mask_pixels));
    const esp_vision_libs_image_view_t mask = {mask_pixels, sizeof(mask_pixels), WIDTH, HEIGHT, 4, ESP_VISION_LIBS_GRAY1};
    for (unsigned op = 0; op < 4; ++op) {
        esp_vision_libs_context_config_t limits = context_configuration();
        limits.workspace_internal_bytes = op == 2 ? 2600 : 512;
        limits.workspace_psram_bytes = 0;
        esp_vision_libs_context_t direct = NULL;
        OK(esp_vision_libs_context_create(&limits, &direct));
        target.data = expected;
        OK(run_convolution_filter(op, reference, &source, NULL, NULL, &target));
        target.data = out;
        memcpy(out, pixels, sizeof(out));
        OK(run_convolution_filter(op, direct, &in_place, &full, NULL, &target));
        CHECK(memcmp(out, expected, sizeof(out)) == 0);
        memcpy(out, pixels, sizeof(out));
        OK(run_convolution_filter(op, direct, &in_place, &partial, &mask, &target));
        OK(esp_vision_libs_context_destroy(&direct));

        limits.workspace_internal_bytes = op == 2 ? 2500 : 0;
        OK(esp_vision_libs_context_create(&limits, &direct));
        memset(padded, 0xa5, sizeof(padded));
        esp_vision_libs_image_buffer_t strided = {padded, sizeof(padded), WIDTH, HEIGHT, PADDED, ESP_VISION_LIBS_GRAY8};
        OK(run_convolution_filter(op, direct, &source, &partial, &mask, &strided));
        for (int y = 0; y < HEIGHT; ++y) {
            for (int x = 0; x < PADDED; ++x) {
                const bool inside = x >= partial.x && x < partial.x + partial.width &&
                                    y >= partial.y && y < partial.y + partial.height;
                const bool selected = inside && ((0x5a >> (x % 8)) & 1);
                if (x < WIDTH) {
                    const uint8_t wanted = selected ? expected[y * WIDTH + x] : pixels[y * WIDTH + x];
                    CHECK(out[y * WIDTH + x] == wanted);
                    CHECK(padded[y * PADDED + x] == wanted);
                } else {
                    CHECK(padded[y * PADDED + x] == 0xa5);
                }
            }
        }
        OK(esp_vision_libs_context_destroy(&direct));
    }
    return 0;
}

static bool gray1_test_pixel(const uint8_t *data, size_t stride, size_t x, size_t y)
{
    return (data[y * stride + x / 8] >> (x % 8)) & 1;
}

static uint8_t gray5_reference(const uint8_t *input, size_t stride, int width, int height, int x, int y,
                               const esp_vision_libs_filter_config_t *config, bool gaussian, bool unsharp)
{
    const int weights[] = {1, 4, 6, 4, 1};
    int sum = 0;
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            const int sy = y + dy < 0 ? 0 : y + dy >= height ? height - 1 : y + dy;
            const int sx = x + dx < 0 ? 0 : x + dx >= width ? width - 1 : x + dx;
            sum += input[sy * stride + sx] * (gaussian ? weights[dy + 2] * weights[dx + 2] : 1);
        }
    }
    const int original = input[y * stride + x];
    if (unsharp) {
        sum = 512 * original - sum;
    }
    int result = gaussian ? sum / 256 : (sum * 2621) / 65536;
    result = result < 0 ? 0 : result > 255 ? 255 : result;
    if (config->threshold) {
        result = ((result - config->offset < original) ^ config->invert) ? 255 : 0;
    }
    return result;
}

static int gray5_rows_contract(void)
{
    enum { STRIDE = 37, HEIGHT = 7, MASK_STRIDE = 9 };
    uint8_t input[STRIDE * HEIGHT + 1], out[sizeof(input)], expected[sizeof(input)], mask_data[MASK_STRIDE * HEIGHT + 1];
    for (size_t i = 0; i < sizeof(input); ++i) {
        input[i] = (i * 13) ^ (i >> 2) ^ (i / STRIDE * 31);
    }
    for (size_t i = 0; i < sizeof(mask_data); ++i) {
        mask_data[i] = (i & 1) ? 0xe7 : 0x5a;
    }
    const int widths[] = {1, 2, 9, 33}, heights[] = {1, 2, 3, HEIGHT};
    esp_vision_libs_context_config_t limits = context_configuration();
    limits.workspace_psram_bytes = 0;
    limits.workspace_internal_bytes = 0;
    esp_vision_libs_context_t separate = NULL;
    OK(esp_vision_libs_context_create(&limits, &separate));
    for (size_t w = 0; w < sizeof(widths) / sizeof(*widths); ++w) {
        const int width = widths[w];
        limits.workspace_internal_bytes = 3 * width;
        esp_vision_libs_context_t in_place = NULL;
        OK(esp_vision_libs_context_create(&limits, &in_place));
        for (size_t h = 0; h < sizeof(heights) / sizeof(*heights); ++h) {
            const int height = heights[h];
            const size_t capacity = (height - 1) * STRIDE + width;
            const esp_vision_libs_rect_t whole = {0, 0, width, height};
            const esp_vision_libs_rect_t inner = {width > 2 ? 1 : 0, height > 2 ? 1 : 0,
                                                  width > 2 ? width - 2 : width, height > 2 ? height - 2 : height
                                                 };
            const esp_vision_libs_image_view_t mask = {
                mask_data + 1, sizeof(mask_data) - 1, width, height, MASK_STRIDE, ESP_VISION_LIBS_GRAY1
            };
            for (unsigned flags = 0; flags < 32; ++flags) {
                const bool alias = flags & 1, gaussian = flags & 2, unsharp = gaussian && (flags & 4);
                const esp_vision_libs_rect_t *roi = flags & 8 ? &inner : &whole;
                const esp_vision_libs_filter_config_t common = {
                    .radius = 2, .mask = flags & 16 ? &mask : NULL, .threshold = flags & 4,
                    .offset = -3, .invert = flags & 8
                };
                const esp_vision_libs_context_t context = alias ? in_place : separate;
                const esp_vision_libs_image_view_t source = {
                    (alias ? out : input) + 1, capacity, width, height, STRIDE, ESP_VISION_LIBS_GRAY8
                };
                esp_vision_libs_image_buffer_t destination = {out + 1, capacity, width, height, STRIDE, ESP_VISION_LIBS_GRAY8};
                if (alias) {
                    memcpy(out, input, sizeof(out));
                } else {
                    memset(out, 0x69, sizeof(out));
                }
                memcpy(expected, out, sizeof(expected));
                for (int y = 0; y < height; ++y) {
                    memcpy(expected + 1 + y * STRIDE, input + 1 + y * STRIDE, width);
                }
                for (int y = roi->y; y < roi->y + roi->height; ++y) {
                    for (int x = roi->x; x < roi->x + roi->width; ++x) {
                        if (!common.mask || gray1_test_pixel(mask.data, MASK_STRIDE, x, y)) {
                            expected[1 + y * STRIDE + x] = gray5_reference(input + 1, STRIDE, width, height,
                                                                           x, y, &common, gaussian, unsharp);
                        }
                    }
                }
                if (gaussian) {
                    const esp_vision_libs_gaussian_config_t config = {common, unsharp, 1.0f, 0.0f};
                    size_t workspace = 0;
                    OK(esp_vision_libs_image_gaussian_workspace(&source, &config, &workspace));
                    CHECK(workspace == (size_t)width * 3);
                    OK(esp_vision_libs_image_gaussian(context, &source, roi, &config, &destination));
                } else {
                    OK(esp_vision_libs_image_mean(context, &source, roi, &common, &destination));
                }
                CHECK(memcmp(out, expected, sizeof(out)) == 0);
            }
        }
        OK(esp_vision_libs_context_destroy(&in_place));
    }
    OK(esp_vision_libs_context_destroy(&separate));
    return 0;
}

static int rgb565_test_luma(unsigned pixel)
{
    const unsigned r = (pixel & 0xf800) >> 8, g = (pixel & 0x07e0) >> 3, b = (pixel & 0x001f) << 3;
    return (38 * (r | (r >> 5)) + 75 * (g | (g >> 6)) + 15 * (b | (b >> 5))) / 128;
}

static int rgb565_mean_rows_contract(void)
{
    uint8_t qvga[120 * 160 * 2] = {0};
    const esp_vision_libs_image_view_t qvga_view = {qvga, sizeof(qvga), 120, 160, 240, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_image_view_t single = {qvga, 2, 1, 1, 2, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_image_view_t gray = {qvga, 1, 1, 1, 1, ESP_VISION_LIBS_GRAY8};
    size_t bytes = 0;
    OK(esp_vision_libs_image_rgb565_mean3_workspace(&qvga_view, &bytes));
    CHECK(bytes == 480);
    OK(esp_vision_libs_image_rgb565_mean3_workspace(&single, &bytes));
    CHECK(bytes == 4);
    CHECK(esp_vision_libs_image_rgb565_mean3_workspace(&gray, &bytes) == ESP_VISION_LIBS_UNSUPPORTED);
    CHECK(esp_vision_libs_image_rgb565_mean3_workspace(NULL, &bytes) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(bytes == 4);
    enum { WIDTH = 5, HEIGHT = 4, STRIDE = 13 };
    uint8_t input[1 + HEIGHT * STRIDE], out[sizeof(input)], expected[sizeof(input)];
    const uint8_t mask_pixels[4 * HEIGHT] = {0x15, 0, 0, 0, 0x07, 0, 0, 0, 0x1a, 0, 0, 0, 0x19};
    const esp_vision_libs_image_view_t mask = {mask_pixels, sizeof(mask_pixels), WIDTH, HEIGHT, 4, ESP_VISION_LIBS_GRAY1};
    const esp_vision_libs_rect_t roi = {1, 1, WIDTH - 2, HEIGHT - 2};
    memset(input, 0xbe, sizeof(input));
    for (int y = 0; y < HEIGHT; ++y) {
        for (int x = 0; x < WIDTH; ++x) {
            const unsigned value = x < 2 ? 0xffffu : (0x9c17u * x + 0x1bdu * y) & 0xffffu;
            input[1 + y * STRIDE + 2 * x] = value;
            input[2 + y * STRIDE + 2 * x] = value >> 8;
        }
    }
    esp_vision_libs_context_config_t limits = context_configuration();
    limits.workspace_internal_bytes = limits.workspace_psram_bytes = 0;
    esp_vision_libs_context_t separate = NULL, in_place = NULL, insufficient = NULL;
    OK(esp_vision_libs_context_create(&limits, &separate));
    const esp_vision_libs_image_view_t full = {
        input + 1, sizeof(input) - 1, WIDTH, HEIGHT, STRIDE, ESP_VISION_LIBS_RGB565_LE
    };
    OK(esp_vision_libs_image_rgb565_mean3_workspace(&full, &bytes));
    CHECK(bytes == 4 * WIDTH);
    limits.workspace_internal_bytes = bytes - 1;
    OK(esp_vision_libs_context_create(&limits, &insufficient));
    limits.workspace_internal_bytes = bytes;
    OK(esp_vision_libs_context_create(&limits, &in_place));
    esp_vision_libs_image_buffer_t dest = {out + 1, sizeof(out) - 1, WIDTH, HEIGHT, STRIDE, ESP_VISION_LIBS_RGB565_LE};
    for (unsigned flags = 0; flags < 16; ++flags) {
        const bool alias = flags & 1, cropped = flags & 2;
        const esp_vision_libs_filter_config_t config = {
            .radius = 1, .threshold = flags & 4, .invert = cropped, .offset = cropped ? INT32_MIN + 255 : INT32_MAX - 255,
            .mask = flags & 8 ? &mask : NULL
        };
        const esp_vision_libs_image_view_t source = {
            (alias ? out : input) + 1, sizeof(input) - 1, WIDTH, HEIGHT, STRIDE, ESP_VISION_LIBS_RGB565_LE
        };
        memset(out, 0xa5, sizeof(out));
        if (alias) {
            memcpy(out, input, sizeof(out));
        }
        memcpy(expected, out, sizeof(out));
        for (int y = cropped ? 1 : 0; y < HEIGHT - cropped; ++y) {
            for (int x = cropped ? 1 : 0; x < WIDTH - cropped; ++x) {
                const size_t off = 1 + y * STRIDE + 2 * x;
                unsigned value = input[off] | (input[off + 1] << 8);
                if (!config.mask || gray1_test_pixel(mask_pixels, 4, x, y)) {
                    unsigned r = 0, g = 0, b = 0;
                    for (int j = y - 1; j <= y + 1; ++j) {
                        const int sy = j < 0 ? 0 : j >= HEIGHT ? HEIGHT - 1 : j;
                        for (int i = x - 1; i <= x + 1; ++i) {
                            const int sx = i < 0 ? 0 : i >= WIDTH ? WIDTH - 1 : i;
                            const uint8_t *p = input + 1 + sy * STRIDE + sx * 2;
                            const unsigned pixel = p[0] | (p[1] << 8);
                            r += pixel >> 11;
                            g += (pixel >> 5) & 63;
                            b += pixel & 31;
                        }
                    }
                    const unsigned avg = ((r * 7281 / 65536) << 11) | ((g * 7281 / 65536) << 5) | (b * 7281 / 65536);
                    value = config.threshold ?
                            (((rgb565_test_luma(avg) - config.offset < rgb565_test_luma(value)) ^ config.invert) ? 0xffff : 0) : avg;
                }
                expected[off] = value;
                expected[off + 1] = value >> 8;
            }
        }
        if (alias) {
            CHECK(esp_vision_libs_image_mean(insufficient, &source, cropped ? &roi : NULL, &config, &dest) ==
                  ESP_VISION_LIBS_NO_MEMORY);
            CHECK(memcmp(out, input, sizeof(out)) == 0);
        }
        OK(esp_vision_libs_image_mean(alias ? in_place : separate, &source, cropped ? &roi : NULL, &config, &dest));
        CHECK(memcmp(out, expected, sizeof(out)) == 0);
    }
    OK(esp_vision_libs_context_destroy(&in_place));
    OK(esp_vision_libs_context_destroy(&insufficient));
    OK(esp_vision_libs_context_destroy(&separate));
    return 0;
}

static int rgb565_morph_rows_contract(void)
{
    uint8_t pixels[] = {0xa5, 0xe3, 0x08, 0, 0, 0xe7, 0x07, 0x5a,
                        0x1f, 0x00, 0, 0, 0x2d, 0xfe, 0x5a
                       };
    uint8_t out[sizeof(pixels)], expected[sizeof(pixels)];
    const esp_vision_libs_image_view_t source = {pixels + 1, sizeof(pixels) - 1, 3, 2, 7, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_image_buffer_t destination = {out + 1, sizeof(out) - 1, 3, 2, 7, ESP_VISION_LIBS_RGB565_LE};
    const uint8_t mask_data[8] = {5, 0, 0, 0, 5};
    const esp_vision_libs_image_view_t mask = {mask_data, sizeof(mask_data), 3, 2, 4, ESP_VISION_LIBS_GRAY1};
    const esp_vision_libs_morphology_config_t config = {.radius = 1, .threshold = 3, .mask = &mask};
    esp_vision_libs_context_config_t limits = context_configuration();
    limits.workspace_internal_bytes = 24; // Four width*2 rows, with no full-frame staging.
    limits.workspace_psram_bytes = 0;
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&limits, &context));
    memset(out, 0x81, sizeof(out));
    memcpy(expected, out, sizeof(expected));
    // Close retains white in the first and last columns (six nonzero neighbors).
    for (size_t y = 0; y < 2; ++y) {
        const size_t row = 1 + y * 7;
        memcpy(expected + row, pixels + row, 6);
        expected[row] = ~pixels[row];
        expected[row + 1] = ~pixels[row + 1];
        expected[row + 4] = ~pixels[row + 4];
        expected[row + 5] = ~pixels[row + 5];
    }
    OK(esp_vision_libs_image_black_hat(context, &source, NULL, &config, &destination));
    CHECK(memcmp(out, expected, sizeof(out)) == 0);
    OK(esp_vision_libs_context_destroy(&context));
    return 0;
}

static int rgb565_morph_aligned_contract(esp_vision_libs_context_t context)
{
    enum { STRIDE = 80, HEIGHT = 4 };
    _Alignas(16) uint8_t source[STRIDE * HEIGHT], out[sizeof(source)], expected[sizeof(source)];
    const int widths[] = {23, 24, 32, 33};
    for (size_t i = 0; i < sizeof(widths) / sizeof(*widths); ++i) {
        const int width = widths[i];
        const esp_vision_libs_rect_t full = {0, 0, width, HEIGHT};
        const esp_vision_libs_rect_t crop = {3, 1, width - 4, HEIGHT - 2};
        memset(source, 0xa5, sizeof(source));
        for (int y = 0; y < HEIGHT; ++y) {
            for (int x = 0; x < width; ++x) {
                const unsigned k = x * 131 + y * 257;
                unsigned value = (x + y) % 3 == 0 ? 0 : (k & 1 ? (k & 255) << 8 : k & 255);
                source[y * STRIDE + x * 2] = value;
                source[y * STRIDE + x * 2 + 1] = value >> 8;
            }
        }
        for (unsigned options = 0; options < 8; ++options) {
            const bool alias = options & 1, erode = options & 2;
            const esp_vision_libs_rect_t *roi = options & 4 ? &crop : &full;
            const esp_vision_libs_image_view_t input = {
                alias ? out : source, sizeof(source), width, HEIGHT, STRIDE, ESP_VISION_LIBS_RGB565_LE
            };
            esp_vision_libs_image_buffer_t result = {out, sizeof(out), width, HEIGHT, STRIDE, ESP_VISION_LIBS_RGB565_LE};
            for (unsigned cutoff = 0; cutoff <= 9; ++cutoff) {
                if (alias) {
                    memcpy(out, source, sizeof(out));
                } else {
                    memset(out, 0x5a, sizeof(out));
                }
                memcpy(expected, out, sizeof(expected));
                for (int y = 0; y < HEIGHT; ++y) {
                    memcpy(expected + y * STRIDE, source + y * STRIDE, width * 2);
                }
                for (int y = roi->y; y < roi->y + roi->height; ++y) {
                    for (int x = roi->x; x < roi->x + roi->width; ++x) {
                        unsigned count = 0;
                        for (int dy = -1; dy <= 1; ++dy) {
                            for (int dx = -1; dx <= 1; ++dx) {
                                const int sy = y + dy < 0 ? 0 : y + dy >= HEIGHT ? HEIGHT - 1 : y + dy;
                                const int sx = x + dx < 0 ? 0 : x + dx >= width ? width - 1 : x + dx;
                                const size_t p = sy * STRIDE + sx * 2;
                                count += (source[p] | source[p + 1]) != 0;
                            }
                        }
                        if (erode ? count < 9 - cutoff : count > cutoff) {
                            const size_t p = y * STRIDE + x * 2;
                            expected[p] = expected[p + 1] = erode ? 0 : 255;
                        }
                    }
                }
                const esp_vision_libs_morphology_config_t config = {.radius = 1, .threshold = cutoff};
                if (erode) {
                    OK(esp_vision_libs_image_erode(context, &input, roi, &config, &result));
                } else {
                    OK(esp_vision_libs_image_dilate(context, &input, roi, &config, &result));
                }
                CHECK(memcmp(out, expected, sizeof(out)) == 0);
            }
        }
    }
    return 0;
}

static bool gray3_fixture_selected(const esp_vision_libs_image_view_t *mask, size_t x, size_t y)
{
    return !mask || gray1_test_pixel(mask->data, mask->stride_bytes, x, y);
}

static void gray3_reference_row(const uint8_t *source, uint8_t *out, unsigned width,
                                unsigned height, unsigned stride, const esp_vision_libs_rect_t *roi,
                                unsigned rank, unsigned cutoff, bool erode, const esp_vision_libs_image_view_t *mask)
{
    for (int y = roi->y; y < roi->y + roi->height; ++y) {
        for (int x = roi->x; x < roi->x + roi->width; ++x) {
            if (!gray3_fixture_selected(mask, x, y)) {
                continue;
            }
            unsigned used = 0, nonzero = 0;
            uint8_t sorted[9];
            for (int dy = -1; dy <= 1; ++dy) {
                unsigned sy = y + dy < 0 ? 0 : (unsigned)(y + dy) >= height ? height - 1 : (unsigned)(y + dy);
                for (int dx = -1; dx <= 1; ++dx) {
                    unsigned sx = x + dx < 0 ? 0 : (unsigned)(x + dx) >= width ? width - 1 : (unsigned)(x + dx);
                    const uint8_t pixel = source[sy * stride + sx];
                    nonzero += pixel != 0;
                    unsigned i = used++;
                    for (; i && sorted[i - 1] > pixel; --i) {
                        sorted[i] = sorted[i - 1];
                    }
                    sorted[i] = pixel;
                }
            }
            const unsigned position = y * stride + x;
            if (rank) {
                out[position] = sorted[rank - 1] & 0xfc;
            } else if (erode) {
                out[position] = nonzero < 9 - cutoff ? 0 : source[position];
            } else {
                out[position] = nonzero > cutoff ? 255 : source[position];
            }
        }
    }
}

static int gray3_aligned_spans_contract(esp_vision_libs_context_t context)
{
    enum { STRIDE = 80, HEIGHT = 4, STORAGE = STRIDE * HEIGHT, MASK_STRIDE = 13 };
    _Alignas(16) uint8_t input[STORAGE], output[STORAGE];
    uint8_t expected[STORAGE], intermediate[STORAGE];
    uint8_t mask_data[MASK_STRIDE * HEIGHT];
    typedef esp_vision_libs_status_t (*morph_fn)(
        esp_vision_libs_context_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_rect_t *,
        const esp_vision_libs_morphology_config_t *, esp_vision_libs_image_buffer_t *);
    const morph_fn morphology[] = {esp_vision_libs_image_erode, esp_vision_libs_image_dilate,
                                   esp_vision_libs_image_open, esp_vision_libs_image_close,
                                   esp_vision_libs_image_top_hat, esp_vision_libs_image_black_hat
                                  };
    const unsigned widths[] = {47, 48, 64, 65};
    for (size_t shape = 0; shape < sizeof(widths) / sizeof(*widths); ++shape) {
        const unsigned width = widths[shape];
        const size_t capacity = STRIDE * (HEIGHT - 1) + width;
        const esp_vision_libs_rect_t full = {0, 0, width, HEIGHT};
        const esp_vision_libs_rect_t inner = {11, 1, width - 15, HEIGHT - 2};
        const esp_vision_libs_image_view_t source = {input, capacity, width, HEIGHT, STRIDE, ESP_VISION_LIBS_GRAY8};
        const esp_vision_libs_image_view_t mask = {mask_data, sizeof(mask_data), width, HEIGHT, MASK_STRIDE, ESP_VISION_LIBS_GRAY1};
        esp_vision_libs_image_view_t same = source;
        same.data = output;
        esp_vision_libs_image_buffer_t destination = {output, capacity, width, HEIGHT, STRIDE, ESP_VISION_LIBS_GRAY8};
        memset(input, 0xa5, sizeof(input));
        memset(mask_data, 0xff, sizeof(mask_data));
        for (unsigned y = 0; y < HEIGHT; ++y) {
            mask_data[y * MASK_STRIDE + 1] = 0x5a;
            mask_data[y * MASK_STRIDE + 7] = 0x3c;
            for (unsigned x = 0; x < width; ++x) {
                const unsigned index = x + width * y;
                input[y * STRIDE + x] = index % 6 ? index * 37 : 0;
            }
        }
        for (unsigned mode = 0; mode < 8; ++mode) {
            const esp_vision_libs_rect_t *roi = mode & 2 ? &inner : &full;
            const esp_vision_libs_image_view_t *read = mode & 1 ? &same : &source;
            const esp_vision_libs_image_view_t *selected = mode & 4 ? &mask : NULL;
            for (unsigned rank = 0; rank <= 9; ++rank) {
                const esp_vision_libs_median_config_t median = {
                    .common = {.radius = 1, .mask = selected},
                    .percentile = rank == 9 ? 1.0f : (rank + 0.25f) / 9.0f
                };
                memcpy(output, input, sizeof(output));
                memcpy(expected, input, sizeof(expected));
                if (rank) {
                    gray3_reference_row(input, expected, width, HEIGHT, STRIDE, roi, rank, 0, false, selected);
                } else {
                    for (int y = roi->y; y < roi->y + roi->height; ++y) {
                        for (int x = roi->x; x < roi->x + roi->width; ++x) {
                            if (gray3_fixture_selected(selected, x, y)) {
                                expected[y * STRIDE + x] = 252;
                            }
                        }
                    }
                }
                OK(esp_vision_libs_image_median(context, read, roi, &median, &destination));
                CHECK(memcmp(output, expected, sizeof(output)) == 0);
            }
            for (unsigned cutoff = 0; cutoff <= 9; ++cutoff) {
                const esp_vision_libs_morphology_config_t config = {.radius = 1, .threshold = cutoff, .mask = selected};
                for (size_t op = 0; op < sizeof(morphology) / sizeof(*morphology); ++op) {
                    memcpy(output, input, sizeof(output));
                    memcpy(expected, input, sizeof(expected));
                    if (op < 2) {
                        gray3_reference_row(input, expected, width, HEIGHT, STRIDE, roi, 0, cutoff, op == 0, selected);
                    } else {
                        const bool open = !(op & 1);
                        memcpy(intermediate, input, sizeof(intermediate));
                        gray3_reference_row(input, intermediate, width, HEIGHT, STRIDE, &full, 0, cutoff, open, selected);
                        gray3_reference_row(intermediate, expected, width, HEIGHT, STRIDE, roi, 0, cutoff, !open, selected);
                        if (op >= 4) {
                            for (int y = roi->y; y < roi->y + roi->height; ++y) {
                                for (int x = roi->x; x < roi->x + roi->width; ++x) {
                                    if (!gray3_fixture_selected(selected, x, y)) {
                                        continue;
                                    }
                                    const size_t i = y * STRIDE + x;
                                    const int delta = (int)expected[i] - input[i];
                                    expected[i] = delta < 0 ? -delta : delta;
                                }
                            }
                        }
                    }
                    OK(morphology[op](context, read, roi, &config, &destination));
                    CHECK(memcmp(output, expected, sizeof(output)) == 0);
                }
            }
        }
    }
    return 0;
}

static void gray1_test_write(uint8_t *data, size_t stride, size_t x, size_t y, bool set)
{
    uint8_t *byte = &data[y * stride + x / 8];
    const unsigned bit = 1U << (x % 8);
    *byte = (*byte & ~bit) | (set ? bit : 0);
}

static unsigned gray1_test_count(const uint8_t *data, size_t stride, int width, int height, int x, int y)
{
    unsigned count = 0;
    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            const int sx = x + i < 0 ? 0 : x + i >= width ? width - 1 : x + i;
            const int sy = y + j < 0 ? 0 : y + j >= height ? height - 1 : y + j;
            count += gray1_test_pixel(data, stride, sx, sy);
        }
    }
    return count;
}

static void gray1_morph_reference(const uint8_t *source, uint8_t *output, size_t stride,
                                  int width, int height, const esp_vision_libs_rect_t *roi,
                                  unsigned cutoff, bool erosion, const uint8_t *hat, const esp_vision_libs_image_view_t *mask)
{
    for (int y = roi->y; y < roi->y + roi->height; ++y) {
        for (int x = roi->x; x < roi->x + roi->width; ++x) {
            if (!gray3_fixture_selected(mask, x, y)) {
                continue;
            }
            const unsigned count = gray1_test_count(source, stride, width, height, x, y);
            const bool center = gray1_test_pixel(source, stride, x, y);
            bool result = erosion ? center && count >= 9 - cutoff : center || count > cutoff;
            if (hat) {
                result ^= gray1_test_pixel(hat, stride, x, y);
            }
            gray1_test_write(output, stride, x, y, result);
        }
    }
}

static int gray1_morph_contract(void)
{
    typedef esp_vision_libs_status_t (*morph_fn)(
        esp_vision_libs_context_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_rect_t *,
        const esp_vision_libs_morphology_config_t *, esp_vision_libs_image_buffer_t *);
    const morph_fn morphology[] = {esp_vision_libs_image_erode, esp_vision_libs_image_dilate,
                                   esp_vision_libs_image_open, esp_vision_libs_image_close,
                                   esp_vision_libs_image_top_hat, esp_vision_libs_image_black_hat
                                  };
    const int widths[] = {1, 2, 31, 32, 33, 63, 64, 65};
    const int heights[] = {1, 2, 7};
    enum { STRIDE = 15, STORAGE = STRIDE * 7 + 2, ROW_BYTES = 12 };
    uint8_t input[STORAGE], output[STORAGE], stage[STORAGE], expected[STORAGE], mask_data[STORAGE];
    uint32_t random = UINT32_C(0x4fc730e1);
    memset(mask_data, 0x5a, sizeof(mask_data));
    esp_vision_libs_context_config_t limits = context_configuration();
    limits.workspace_internal_bytes = 3 * ROW_BYTES;
    limits.workspace_psram_bytes = 0;
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&limits, &context));

    for (size_t w = 0; w < sizeof(widths) / sizeof(*widths); ++w) {
        for (size_t h = 0; h < sizeof(heights) / sizeof(*heights); ++h) {
            const int width = widths[w], height = heights[h];
            const size_t capacity = STRIDE * (height - 1) + (size_t)((width + 31) / 32) * 4;
            const esp_vision_libs_rect_t full = {0, 0, width, height};
            const esp_vision_libs_rect_t inner = {width > 2 ? 1 : 0, height > 2 ? 1 : 0,
                                                  width > 2 ? width - 2 : width, height > 2 ? height - 2 : height
                                                 };
            const esp_vision_libs_image_view_t separate = {input + 1, capacity, width, height, STRIDE, ESP_VISION_LIBS_GRAY1};
            const esp_vision_libs_image_view_t in_place = {output + 1, capacity, width, height, STRIDE, ESP_VISION_LIBS_GRAY1};
            const esp_vision_libs_image_view_t mask = {mask_data + 1, capacity, width, height, STRIDE, ESP_VISION_LIBS_GRAY1};
            esp_vision_libs_image_buffer_t destination = {output + 1, capacity, width, height, STRIDE, ESP_VISION_LIBS_GRAY1};
            for (size_t i = 0; i < sizeof(input); ++i) {
                random = random * UINT32_C(1664525) + UINT32_C(1013904223);
                input[i] = random >> 24;
            }
            for (unsigned mode = 0; mode < 8; ++mode) {
                const bool alias = mode & 1;
                const esp_vision_libs_rect_t *roi = mode & 2 ? &inner : &full;
                const esp_vision_libs_image_view_t *source = alias ? &in_place : &separate;
                const esp_vision_libs_image_view_t *selected = mode & 4 ? &mask : NULL;
                for (unsigned cutoff = 0; cutoff <= 9; ++cutoff) {
                    const esp_vision_libs_morphology_config_t config = {.radius = 1, .threshold = cutoff, .mask = selected};
                    for (size_t op = 0; op < sizeof(morphology) / sizeof(*morphology); ++op) {
                        if (alias) {
                            memcpy(output, input, sizeof(output));
                        } else {
                            memset(output, 0x5a, sizeof(output));
                        }
                        memcpy(expected, output, sizeof(expected));
                        for (int y = 0; y < height; ++y) {
                            for (int x = 0; x < width; ++x) {
                                gray1_test_write(expected + 1, STRIDE, x, y, gray1_test_pixel(input + 1, STRIDE, x, y));
                            }
                        }
                        if (op < 2) {
                            gray1_morph_reference(input + 1, expected + 1, STRIDE, width, height, roi,
                                                  cutoff, op == 0, NULL, selected);
                        } else {
                            const bool opening = !(op & 1);
                            memcpy(stage, input, sizeof(stage));
                            gray1_morph_reference(input + 1, stage + 1, STRIDE, width, height, &full,
                                                  cutoff, opening, NULL, selected);
                            gray1_morph_reference(stage + 1, expected + 1, STRIDE, width, height, roi,
                                                  cutoff, !opening, op >= 4 ? input + 1 : NULL, selected);
                        }
                        OK(morphology[op](context, source, roi, &config, &destination));
                        CHECK(memcmp(output, expected, sizeof(output)) == 0);
                    }
                }
            }
        }
    }
    OK(esp_vision_libs_context_destroy(&context));
    return 0;
}

static int gray1_order_filters_contract(void)
{
    enum { WIDTH = 65, HEIGHT = 7, STRIDE = 15, STORAGE = STRIDE * HEIGHT + 2 };
    uint8_t input[STORAGE], output[STORAGE], expected[STORAGE];
    const esp_vision_libs_rect_t inner = {1, 1, WIDTH - 2, HEIGHT - 2};
    const esp_vision_libs_image_view_t separate = {input + 1, STORAGE - 2, WIDTH, HEIGHT, STRIDE, ESP_VISION_LIBS_GRAY1};
    const esp_vision_libs_image_view_t in_place = {output + 1, STORAGE - 2, WIDTH, HEIGHT, STRIDE, ESP_VISION_LIBS_GRAY1};
    esp_vision_libs_image_buffer_t destination = {output + 1, STORAGE - 2, WIDTH, HEIGHT, STRIDE, ESP_VISION_LIBS_GRAY1};
    uint32_t random = UINT32_C(0x283df671);
    for (size_t i = 0; i < sizeof(input); ++i) {
        random = random * UINT32_C(1664525) + UINT32_C(1013904223);
        input[i] = random >> 24;
    }
    esp_vision_libs_context_config_t limits = context_configuration();
    limits.workspace_internal_bytes = 24;
    limits.workspace_psram_bytes = 0;
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&limits, &context));
    const int offsets[] = {-2, 0, 1, 2};
    const float biases[] = {0.0f, 0.5f, 1.0f};
    for (unsigned alias = 0; alias < 2; ++alias) {
        const esp_vision_libs_image_view_t *source = alias ? &in_place : &separate;
        for (unsigned threshold = 0; threshold < 9; ++threshold) {
            const esp_vision_libs_filter_config_t common = {
                .radius = 1, .threshold = threshold < 8, .invert = (threshold & 4) != 0,
                .offset = offsets[threshold & 3]
            };
            for (unsigned op = 0; op < 14; ++op) {
                if (alias) {
                    memcpy(output, input, sizeof(output));
                } else {
                    memset(output, 0x5a, sizeof(output));
                }
                memcpy(expected, output, sizeof(expected));
                for (int y = 0; y < HEIGHT; ++y) {
                    for (int x = 0; x < WIDTH; ++x) {
                        const bool original = gray1_test_pixel(input + 1, STRIDE, x, y);
                        bool value = original;
                        if (x > 0 && x < WIDTH - 1 && y > 0 && y < HEIGHT - 1) {
                            const unsigned count = gray1_test_count(input + 1, STRIDE, WIDTH, HEIGHT, x, y);
                            if (op <= 9) {
                                value = count >= op;
                            } else if (op == 10) {
                                value = count > 4;
                            } else {
                                const float bias = biases[op - 11];
                                value = (int)((count == 9) * (1.0f - bias) + (count > 0) * bias);
                            }
                            if (common.threshold) {
                                value = ((uint32_t)(value - common.offset) < (uint32_t)original) ^ common.invert;
                            }
                        }
                        gray1_test_write(expected + 1, STRIDE, x, y, value);
                    }
                }
                if (op <= 9) {
                    const esp_vision_libs_median_config_t config = {common, op == 9 ? 1.0f : (op + 0.25f) / 9.0f};
                    OK(esp_vision_libs_image_median(context, source, &inner, &config, &destination));
                } else if (op == 10) {
                    OK(esp_vision_libs_image_mode(context, source, &inner, &common, &destination));
                } else {
                    const esp_vision_libs_midpoint_config_t config = {common, biases[op - 11]};
                    OK(esp_vision_libs_image_midpoint(context, source, &inner, &config, &destination));
                }
                CHECK(memcmp(output, expected, sizeof(output)) == 0);
            }
        }
    }
    OK(esp_vision_libs_context_destroy(&context));
    return 0;
}

static int gray8_bounded_filter_contract(esp_vision_libs_context_t reference)
{
    uint8_t pixels[] = {220, 219, 218, 217, 216, 0xa5, 0xa5,
                        120, 119, 118, 117, 116, 0xa5, 0xa5,
                        20,  19,  18,  17,  16, 0xa5, 0xa5
                       };
    uint8_t result[sizeof(pixels)], stage[sizeof(pixels)], expected[sizeof(pixels)];
    esp_vision_libs_image_view_t source = {pixels, sizeof(pixels), 5, 3, 7, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t target = {result, sizeof(result), 5, 3, 7, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_rect_t roi = {2, 1, 2, 1};
    const esp_vision_libs_filter_config_t common = {.radius = 1};
    const esp_vision_libs_midpoint_config_t midpoint = {.common = common, .bias = 0.5f};
    const esp_vision_libs_histeq_config_t equalize = {0};
    const esp_vision_libs_morphology_config_t morphology = {.radius = 1, .threshold = 2};
    const esp_vision_libs_edges_config_t edges = {ESP_VISION_LIBS_EDGE_SIMPLE, 0, 200};
    esp_vision_libs_context_config_t limits = context_configuration();
    limits.workspace_internal_bytes = 20;
    limits.workspace_psram_bytes = 0;
    esp_vision_libs_context_t direct = NULL;
    OK(esp_vision_libs_context_create(&limits, &direct));

    memcpy(result, pixels, sizeof(result));
    source.data = result;
    memcpy(expected, pixels, sizeof(expected));
    expected[9] = expected[10] = 17; /* The second tied window retains the previous mode. */
    OK(esp_vision_libs_image_mode(direct, &source, &roi, &common, &target));
    CHECK(memcmp(result, expected, sizeof(result)) == 0);
    const uint8_t mask_pixels[12] = {[4] = 0x0c};
    const esp_vision_libs_image_view_t mask = {mask_pixels, sizeof(mask_pixels), 5, 3, 4, ESP_VISION_LIBS_GRAY1};
    const esp_vision_libs_filter_config_t masked = {.radius = 1, .mask = &mask};
    memcpy(result, pixels, sizeof(result));
    expected[9] = 219;
    expected[10] = 218; /* A mask selects the first maximizer of each independent window. */
    OK(esp_vision_libs_image_mode(direct, &source, &roi, &masked, &target));
    CHECK(memcmp(result, expected, sizeof(result)) == 0);
    memcpy(result, pixels, sizeof(result));
    expected[9] = 17;
    expected[10] = 16; /* A strictly descending window uses its minimum safely. */
    OK(esp_vision_libs_image_midpoint(direct, &source, &roi, &midpoint, &target));
    CHECK(memcmp(result, expected, sizeof(result)) == 0);

    uint8_t singleton = 120;
    const esp_vision_libs_image_view_t single_source = {&singleton, 1, 1, 1, 1, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t single_target = {&singleton, 1, 1, 1, 1, ESP_VISION_LIBS_GRAY8};
    OK(esp_vision_libs_image_midpoint(direct, &single_source, NULL, &midpoint, &single_target));
    CHECK(singleton == 120);

    pixels[3] = 0;
    pixels[7] = 0;
    pixels[11] = 0;
    pixels[14] = 0;
    memcpy(stage, pixels, sizeof(stage));
    memcpy(expected, pixels, sizeof(expected));
    source.data = stage;
    target.data = stage;
    OK(esp_vision_libs_image_erode(reference, &source, NULL, &morphology, &target));
    OK(esp_vision_libs_image_dilate(reference, &source, &roi, &morphology, &target));
    for (size_t i = 9; i <= 10; ++i) {
        const int delta = (int)pixels[i] - stage[i];
        expected[i] = delta < 0 ? -delta : delta;
    }
    memcpy(result, pixels, sizeof(result));
    source.data = result;
    target.data = result;
    OK(esp_vision_libs_image_top_hat(direct, &source, &roi, &morphology, &target));
    CHECK(memcmp(result, expected, sizeof(result)) == 0);

    const int32_t kernel[9] = {-1, -1, -1, -1, 8, -1, -1, -1, -1};
    const esp_vision_libs_convolve_config_t convolution = {common, kernel, 9, 1.0f, 0.0f};
    const esp_vision_libs_threshold_t threshold = {{0, 0, 0}, {200, 0, 0}};
    const esp_vision_libs_binary_config_t binary = {{&threshold, 1, false}, false, NULL};
    memcpy(stage, pixels, sizeof(stage));
    source.data = stage;
    target.data = stage;
    OK(esp_vision_libs_image_convolve(reference, &source, NULL, &convolution, &target));
    OK(esp_vision_libs_image_binary(reference, &source, NULL, &binary, &target));
    OK(esp_vision_libs_image_erode(reference, &source, NULL, &morphology, &target));
    memcpy(result, pixels, sizeof(result));
    source.data = result;
    target.data = result;
    OK(esp_vision_libs_image_edges(direct, &source, &roi, &edges, &target));
    CHECK(memcmp(result, stage, sizeof(result)) == 0);
    OK(esp_vision_libs_context_destroy(&direct));

    limits.workspace_internal_bytes = 1024;
    OK(esp_vision_libs_context_create(&limits, &direct));
    memcpy(result, pixels, sizeof(result));
    memcpy(expected, pixels, sizeof(expected));
    expected[9] = 170;
    expected[10] = 153;
    OK(esp_vision_libs_image_histeq(direct, &source, &roi, &equalize, &target));
    CHECK(memcmp(result, expected, sizeof(result)) == 0);
    OK(esp_vision_libs_context_destroy(&direct));
    return 0;
}

static int canny_rows_contract(void)
{
    enum { width = 17, height = 11, src_stride = 23, dst_stride = 26 };
    uint8_t input[src_stride * height + 1], output[dst_stride * height + 1], inplace[sizeof(input)];
    memset(input, 0x53, sizeof(input));
    uint32_t pattern = UINT32_C(0xdeadbeef);
    for (size_t y = 0; y < height; ++y) {
        for (size_t x = 0; x < width; ++x) {
            pattern ^= pattern << 13;
            pattern ^= pattern >> 17;
            pattern ^= pattern << 5;
            input[y * src_stride + x + 1] = pattern >> 11;
        }
    }
    const esp_vision_libs_image_view_t source = {input + 1, sizeof(input) - 1, width, height, src_stride, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t aliased = {inplace + 1, sizeof(inplace) - 1, width, height, src_stride, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t separate = {output + 1, sizeof(output) - 1, width, height, dst_stride, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t direct = {inplace + 1, sizeof(inplace) - 1, width, height, src_stride, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_rect_t roi = {3, 2, 12, 7}, tiny = {3, 2, 2, 7};
    const esp_vision_libs_rect_t *const regions[] = {NULL, &roi, &tiny};
    const esp_vision_libs_edges_config_t config = {ESP_VISION_LIBS_EDGE_CANNY, 18, 34};
    // Whole-frame hashes from the previous full-gradient implementation.
    const uint32_t expected[] = {UINT32_C(0xf489763d), UINT32_C(0x57f1a7f6), UINT32_C(0x740233cd)};

    esp_vision_libs_context_config_t limits = context_configuration();
    limits.workspace_internal_bytes = 16;
    limits.workspace_psram_bytes = 0;
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&limits, &context));
    memset(output, 0xa5, sizeof(output));
    CHECK(esp_vision_libs_image_edges(context, &source, &roi, &config, &separate) == ESP_VISION_LIBS_NO_MEMORY);
    for (size_t i = 0; i < sizeof(output); ++i) {
        CHECK(output[i] == 0xa5);
    }
    OK(esp_vision_libs_context_destroy(&context));

    for (size_t test = 0; test < sizeof(expected) / sizeof(*expected); ++test) {
        size_t workspace;
        OK(esp_vision_libs_image_canny_workspace(&source, regions[test], &workspace));
        CHECK(workspace < 256);
        limits.workspace_internal_bytes = workspace;
        OK(esp_vision_libs_context_create(&limits, &context));
        memset(output, 0xa5, sizeof(output));
        memcpy(inplace, input, sizeof(input));
        OK(esp_vision_libs_image_edges(context, &source, regions[test], &config, &separate));
        OK(esp_vision_libs_image_edges(context, &aliased, regions[test], &config, &direct));
        OK(esp_vision_libs_context_destroy(&context));

        uint32_t hash = UINT32_C(2166136261);
        CHECK(output[0] == 0xa5 && inplace[0] == 0x53);
        for (size_t y = 0; y < height; ++y) {
            const uint8_t *row = output + y * dst_stride + 1;
            CHECK(memcmp(row, inplace + y * src_stride + 1, width) == 0);
            for (size_t x = 0; x < width; ++x) {
                hash = (hash ^ row[x]) * UINT32_C(16777619);
            }
            for (size_t x = width; x < dst_stride; ++x) {
                CHECK(row[x] == 0xa5);
            }
            for (size_t x = width; x < src_stride; ++x) {
                CHECK(inplace[y * src_stride + x + 1] == 0x53);
            }
        }
        CHECK(hash == expected[test]);
    }
    return 0;
}

static esp_vision_libs_status_t workspace_filter_run(esp_vision_libs_context_t context,
                                                     esp_vision_libs_filter_workspace_kind_t kind, esp_vision_libs_image_buffer_t *image,
                                                     uint32_t radius, const esp_vision_libs_image_view_t *mask)
{
    const esp_vision_libs_image_view_t source = {
        image->data, image->capacity_bytes, image->width, image->height, image->stride_bytes, image->format
    };
    const esp_vision_libs_filter_config_t common = {.mask = mask, .radius = radius};
    const esp_vision_libs_morphology_config_t morph = {radius, 0, mask};
    int32_t kernel[49] = {0};
    const size_t area = (radius * 2 + 1) * (radius * 2 + 1);
    kernel[area / 2] = 1;
    const esp_vision_libs_histeq_config_t histeq = {.mask = mask};
    const esp_vision_libs_median_config_t median = {common, 0.5f};
    const esp_vision_libs_midpoint_config_t midpoint = {common, 0.5f};
    const esp_vision_libs_convolve_config_t convolve = {common, kernel, area, 1.0f, 0.0f};
    const esp_vision_libs_gaussian_config_t gaussian = {common, false, 1.0f, 0.0f};
    const esp_vision_libs_laplacian_config_t laplacian = {common, false, 1.0f, 0.0f};
    const esp_vision_libs_bilateral_config_t bilateral = {common, 0.1f, 1.0f};
    switch (kind) {
    case ESP_VISION_LIBS_FILTER_HISTEQ:
        return esp_vision_libs_image_histeq(context, &source, NULL, &histeq, image);
    case ESP_VISION_LIBS_FILTER_MEAN:
        return esp_vision_libs_image_mean(context, &source, NULL, &common, image);
    case ESP_VISION_LIBS_FILTER_MEDIAN:
        return esp_vision_libs_image_median(context, &source, NULL, &median, image);
    case ESP_VISION_LIBS_FILTER_MODE:
        return esp_vision_libs_image_mode(context, &source, NULL, &common, image);
    case ESP_VISION_LIBS_FILTER_MIDPOINT:
        return esp_vision_libs_image_midpoint(context, &source, NULL, &midpoint, image);
    case ESP_VISION_LIBS_FILTER_CONVOLVE:
        return esp_vision_libs_image_convolve(context, &source, NULL, &convolve, image);
    case ESP_VISION_LIBS_FILTER_GAUSSIAN:
        return esp_vision_libs_image_gaussian(context, &source, NULL, &gaussian, image);
    case ESP_VISION_LIBS_FILTER_LAPLACIAN:
        return esp_vision_libs_image_laplacian(context, &source, NULL, &laplacian, image);
    case ESP_VISION_LIBS_FILTER_BILATERAL:
        return esp_vision_libs_image_bilateral(context, &source, NULL, &bilateral, image);
    case ESP_VISION_LIBS_FILTER_ERODE_DILATE:
        return esp_vision_libs_image_dilate(context, &source, NULL, &morph, image);
    case ESP_VISION_LIBS_FILTER_OPEN_CLOSE:
        return esp_vision_libs_image_open(context, &source, NULL, &morph, image);
    case ESP_VISION_LIBS_FILTER_HAT:
        return esp_vision_libs_image_top_hat(context, &source, NULL, &morph, image);
    }
    return ESP_VISION_LIBS_INVALID_ARGUMENT;
}

static int queried_filter_workspace_contract(esp_vision_libs_context_t reference)
{
    enum { W = 33, H = 16 };
    const size_t rows[] = {8, W, W * 2};
    _Alignas(16) uint8_t a[(W * 2 + 5) * H], b[sizeof(a)];
    uint8_t mask_data[(W + 3) * H];
    const esp_vision_libs_image_view_t mask = {mask_data, sizeof(mask_data), W, H, W + 3, ESP_VISION_LIBS_GRAY8};
    for (size_t i = 0; i < sizeof(mask_data); ++i) {
        mask_data[i] = (uint8_t)(i * 41);
    }
    for (unsigned format = ESP_VISION_LIBS_GRAY1; format <= ESP_VISION_LIBS_RGB565_LE; ++format) {
        for (unsigned variant = 0; variant < 2; ++variant) {
            const size_t stride = rows[format] + variant * 5;
            for (unsigned kind = ESP_VISION_LIBS_FILTER_HISTEQ; kind <= ESP_VISION_LIBS_FILTER_HAT; ++kind) {
                if (format == ESP_VISION_LIBS_GRAY1 && kind == ESP_VISION_LIBS_FILTER_HISTEQ) {
                    continue;
                }
                for (uint32_t radius = 1; radius <= 3; ++radius) {
                    for (size_t i = 0; i < sizeof(a); ++i) {
                        a[i] = b[i] = (uint8_t)(i * 73 + i / 5);
                    }
                    esp_vision_libs_image_buffer_t image = {a, stride * H, W, H, stride, format};
                    esp_vision_libs_image_buffer_t oracle = {b, stride * H, W, H, stride, format};
                    const esp_vision_libs_image_view_t source = {a, stride * H, W, H, stride, format};
                    const esp_vision_libs_image_view_t *selected = variant ? &mask : NULL;
                    size_t workspace;
                    const uint32_t r = kind == ESP_VISION_LIBS_FILTER_HISTEQ ? 0 : radius;
                    OK(esp_vision_libs_image_filter_workspace(kind, &source, r, selected, &workspace));
                    esp_vision_libs_context_config_t limits = context_configuration();
                    limits.workspace_internal_bytes = workspace;
                    limits.workspace_psram_bytes = 0;
                    esp_vision_libs_context_t bounded = NULL;
                    OK(esp_vision_libs_context_create(&limits, &bounded));
                    OK(workspace_filter_run(bounded, kind, &image, r, selected));
                    OK(workspace_filter_run(reference, kind, &oracle, r, selected));
                    CHECK(memcmp(a, b, sizeof(a)) == 0);
                    esp_vision_libs_memory_info_t memory;
                    OK(esp_vision_libs_context_get_memory_info(bounded, &memory));
                    CHECK(memory.workspace_internal_high_water <= workspace);
                    OK(esp_vision_libs_context_destroy(&bounded));
                }
            }
        }
    }
    return 0;
}

int vision_libs_s2_filter_contract(void)
{
    esp_vision_libs_context_t context = NULL;
    esp_vision_libs_context_config_t configuration = context_configuration();
    OK(esp_vision_libs_context_create(&configuration, &context));
    CHECK(gray8_bounded_filter_contract(context) == 0);
    CHECK(gray5_rows_contract() == 0);
    CHECK(queried_filter_workspace_contract(context) == 0);
    CHECK(gray3_aligned_spans_contract(context) == 0);
    CHECK(gray1_morph_contract() == 0);
    CHECK(rgb565_mean_rows_contract() == 0);
    CHECK(rgb565_morph_rows_contract() == 0);
    CHECK(rgb565_morph_aligned_contract(context) == 0);
    CHECK(gray1_order_filters_contract() == 0);
    CHECK(packed_convolution_filter_contract(context) == 0);
    CHECK(canny_rows_contract() == 0);
    uint8_t input[25], output[25];
    memset(input, 45, sizeof(input));
    memset(output, 0xcc, sizeof(output));
    const esp_vision_libs_image_view_t source = {input, 25, 5, 5, 5, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t destination = {output, 25, 5, 5, 5, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_filter_config_t common = {NULL, false, false, 0, 1};
    OK(esp_vision_libs_image_mean(context, &source, NULL, &common, &destination));
    /* Frozen imlib mean uses Q16 reciprocal floor(65536/9), hence 45→44. */
    for (size_t i = 0; i < 25; ++i) {
        CHECK(output[i] == 44);
    }
    const esp_vision_libs_median_config_t median = {common, 0.5f};
    OK(esp_vision_libs_image_median(context, &source, NULL, &median, &destination));
    /* Frozen GRAY8 median bins values into 64 buckets before expansion. */
    for (size_t i = 0; i < 25; ++i) {
        CHECK(output[i] == 44);
    }
    OK(esp_vision_libs_image_mode(context, &source, NULL, &common, &destination));
    CHECK(memcmp(input, output, 25) == 0);
    const esp_vision_libs_midpoint_config_t midpoint = {common, 0.5f};
    OK(esp_vision_libs_image_midpoint(context, &source, NULL, &midpoint, &destination));
    CHECK(memcmp(input, output, 25) == 0);
    const int32_t kernel[9] = {0, 0, 0, 0, 1, 0, 0, 0, 0};
    const esp_vision_libs_convolve_config_t convolve = {common, kernel, 9, 2.0f, 3.0f};
    OK(esp_vision_libs_image_convolve(context, &source, NULL, &convolve, &destination));
    for (size_t i = 0; i < 25; ++i) {
        CHECK(output[i] == 93);
    }
    const esp_vision_libs_gaussian_config_t gaussian = {common, false, 1.0f, 0.0f};
    OK(esp_vision_libs_image_gaussian(context, &source, NULL, &gaussian, &destination));
    CHECK(memcmp(input, output, 25) == 0);
    CHECK(gaussian_direct_contract(context) == 0);
    const esp_vision_libs_bilateral_config_t bilateral = {common, 0.1f, 1.0f};
    OK(esp_vision_libs_image_bilateral(context, &source, NULL, &bilateral, &destination));
    CHECK(memcmp(input, output, 25) == 0);
    const esp_vision_libs_laplacian_config_t laplacian = {common, false, 1.0f, 0.0f};
    OK(esp_vision_libs_image_laplacian(context, &source, NULL, &laplacian, &destination));
    for (size_t i = 0; i < 25; ++i) {
        CHECK(output[i] == 0);
    }
    const esp_vision_libs_histeq_config_t histeq = {false, -1.0f, NULL};
    OK(esp_vision_libs_image_histeq(context, &source, NULL, &histeq, &destination));
    for (size_t i = 0; i < 25; ++i) {
        CHECK(output[i] == 255);
    }
    esp_vision_libs_histeq_config_t adaptive = {true, -1.0f, NULL};
    CHECK(esp_vision_libs_image_histeq(context, &source, NULL, &adaptive, &destination) == ESP_VISION_LIBS_UNSUPPORTED);
    memset(input, 0, sizeof(input));
    input[12] = 255;
    const esp_vision_libs_morphology_config_t morphology = {1, 0, NULL};
    OK(esp_vision_libs_image_dilate(context, &source, NULL, &morphology, &destination));
    for (size_t y = 0; y < 5; ++y) {
        for (size_t x = 0; x < 5; ++x) {
            CHECK(output[y * 5 + x] == (x >= 1 && x <= 3 && y >= 1 && y <= 3 ? 255 : 0));
        }
    }
    OK(esp_vision_libs_image_close(context, &source, NULL, &morphology, &destination));
    CHECK(memcmp(input, output, 25) == 0);
    OK(esp_vision_libs_image_erode(context, &source, NULL, &morphology, &destination));
    for (size_t i = 0; i < 25; ++i) {
        CHECK(output[i] == 0);
    }
    OK(esp_vision_libs_image_open(context, &source, NULL, &morphology, &destination));
    for (size_t i = 0; i < 25; ++i) {
        CHECK(output[i] == 0);
    }
    OK(esp_vision_libs_image_top_hat(context, &source, NULL, &morphology, &destination));
    CHECK(memcmp(input, output, 25) == 0);
    OK(esp_vision_libs_image_black_hat(context, &source, NULL, &morphology, &destination));
    for (size_t i = 0; i < 25; ++i) {
        CHECK(output[i] == 0);
    }
    const esp_vision_libs_threshold_t threshold = {{200, 0, 0}, {255, 0, 0}};
    const esp_vision_libs_binary_config_t binary = {{&threshold, 1, false}, false, NULL};
    OK(esp_vision_libs_image_binary(context, &source, NULL, &binary, &destination));
    CHECK(memcmp(input, output, 25) == 0);
    /* A center impulse of 18 gives floor(18 * 7281 / 65536) = 1. */
    memset(input, 0, sizeof(input));
    input[12] = 18;
    OK(esp_vision_libs_image_mean(context, &source, NULL, &common, &destination));
    for (size_t y = 0; y < 5; ++y) {
        for (size_t x = 0; x < 5; ++x) {
            CHECK(output[y * 5 + x] == (x >= 1 && x <= 3 && y >= 1 && y <= 3 ? 1 : 0));
        }
    }
    /* The same operation in place must read the original neighborhood. */
    destination.data = input;
    OK(esp_vision_libs_image_mean(context, &source, NULL, &common, &destination));
    CHECK(memcmp(input, output, 25) == 0);
    memset(input, 10, sizeof(input));
    destination.data = output;
    const esp_vision_libs_rect_t roi = {2, 2, 1, 1};
    const esp_vision_libs_mask_config_t no_mask = {NULL};
    OK(esp_vision_libs_image_invert(context, &source, &roi, &no_mask, &destination));
    for (size_t i = 0; i < 25; ++i) {
        CHECK(output[i] == (i == 12 ? 245 : 10));
    }
    uint8_t gray_rows[] = {0, 1, 127, 0x6d, 128, 254, 255, 0x6d};
    const esp_vision_libs_image_view_t gray = {gray_rows, sizeof(gray_rows), 3, 2, 4, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t gray_out = {gray_rows, sizeof(gray_rows), 3, 2, 4, ESP_VISION_LIBS_GRAY8};
    OK(esp_vision_libs_image_invert(NULL, &gray, NULL, &no_mask, &gray_out));
    const uint8_t inverted[] = {255, 254, 128, 0x6d, 127, 1, 0, 0x6d};
    CHECK(memcmp(gray_rows, inverted, sizeof(gray_rows)) == 0);
    gray_out.capacity_bytes = 6;
    CHECK(esp_vision_libs_image_invert(NULL, &gray, NULL, &no_mask, &gray_out) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(memcmp(gray_rows, inverted, sizeof(gray_rows)) == 0);

    const uint8_t packed[] = {0xc3, 0xa4, 0x5a, 0x16, 0xd3, 0xaf, 0x84, 0x26};
    uint8_t inverse_bits[] = {0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5};
    const esp_vision_libs_image_view_t bit_source = {packed, sizeof(packed), 10, 2, 4, ESP_VISION_LIBS_GRAY1};
    esp_vision_libs_image_buffer_t bit_destination = {
        inverse_bits, sizeof(inverse_bits), 10, 2, 5, ESP_VISION_LIBS_GRAY1,
    };
    OK(esp_vision_libs_image_invert(context, &bit_source, NULL, &no_mask, &bit_destination));
    const uint8_t inverse_bitmap_expected[] = {0x3c, 0xa7, 0xa5, 0xa5, 0xa5, 0x2c, 0xa4, 0xa5, 0xa5, 0xa5};
    CHECK(memcmp(inverse_bits, inverse_bitmap_expected, sizeof(inverse_bits)) == 0);

    const uint8_t rgb_mask_pixels[] = {
        0, 0, 255, 255, 0xe0, 0x07, 0x00, 0xf8, 0x1f, 0x00, 0xa5,
        255, 255, 0, 0, 0x00, 0xf8, 0xe0, 0x07, 0, 0, 0xa5,
    };
    const esp_vision_libs_image_view_t rgb_mask = {rgb_mask_pixels, sizeof(rgb_mask_pixels), 5, 2, 11,
                                                   ESP_VISION_LIBS_RGB565_LE
                                                  };
    const esp_vision_libs_mask_config_t masked = {&rgb_mask};
    const esp_vision_libs_rect_t masked_roi = {1, 0, 3, 2};
    const uint8_t masked_input[] = {2, 5, 7, 8, 9, 0x6d, 11, 13, 17, 19, 23, 0x6d};
    const esp_vision_libs_image_view_t masked_source = {masked_input, sizeof(masked_input), 5, 2, 6,
                                                        ESP_VISION_LIBS_GRAY8
                                                       };
    uint8_t masked_output[sizeof(masked_input)];
    memset(masked_output, 0xa5, sizeof(masked_output));
    esp_vision_libs_image_buffer_t masked_dest = {masked_output, sizeof(masked_output), 5, 2, 6,
                                                  ESP_VISION_LIBS_GRAY8
                                                 };
    const uint8_t masked_expected[] = {2, 250, 248, 8, 9, 0xa5, 11, 13, 17, 236, 23, 0xa5};
    OK(esp_vision_libs_image_invert(context, &masked_source, &masked_roi, &masked, &masked_dest));
    CHECK(memcmp(masked_output, masked_expected, sizeof(masked_output)) == 0);

    uint8_t packed_during_roi[sizeof(packed)];
    memcpy(packed_during_roi, packed, sizeof(packed));
    const esp_vision_libs_image_view_t packed_source = {packed_during_roi, sizeof(packed_during_roi),
                                                        10, 2, 4, ESP_VISION_LIBS_GRAY1
                                                       };
    const esp_vision_libs_rect_t packed_roi = {7, 0, 3, 2};
    esp_vision_libs_image_buffer_t packed_dest = {packed_during_roi, sizeof(packed_during_roi), 10, 2, 4,
                                                  ESP_VISION_LIBS_GRAY1
                                                 };
    const uint8_t packed_expected[] = {0x43, 0xa7, 0x5a, 0x16, 0x53, 0xac, 0x84, 0x26};
    OK(esp_vision_libs_image_invert(context, &packed_source, &packed_roi, &no_mask, &packed_dest));
    CHECK(memcmp(packed_during_roi, packed_expected, sizeof(packed_during_roi)) == 0);

    // Exercise aligned groups, word and byte tails, and an unaligned row.
    enum { invert_width = 85, invert_stride = 88, invert_bytes = 2 * invert_stride };
    _Alignas(16) uint8_t gray_batch[invert_bytes + 4], gray_separate[invert_bytes + 4];
    for (size_t offset = 0; offset <= 1; ++offset) {
        for (size_t i = 0; i < sizeof(gray_batch); ++i) {
            gray_batch[i] = (uint8_t)(i * 57 + 25);
        }
        memset(gray_separate, 0x6d, sizeof(gray_separate));
        const esp_vision_libs_image_view_t wide_gray = {
            gray_batch + offset, invert_bytes, invert_width, 2, invert_stride, ESP_VISION_LIBS_GRAY8,
        };
        esp_vision_libs_image_buffer_t wide_result = {
            gray_separate + offset, invert_bytes, invert_width, 2, invert_stride, ESP_VISION_LIBS_GRAY8,
        };
        OK(esp_vision_libs_image_invert(context, &wide_gray, NULL, &no_mask, &wide_result));
        wide_result.data = gray_batch + offset;
        OK(esp_vision_libs_image_invert(NULL, &wide_gray, NULL, &no_mask, &wide_result));
        for (size_t i = 0; i < sizeof(gray_batch); ++i) {
            const uint8_t value = (uint8_t)(i * 57 + 25);
            const bool active = i >= offset && i - offset < invert_bytes && (i - offset) % invert_stride < invert_width;
            CHECK(gray_batch[i] == (active ? (value ^ 255) : value));
            CHECK(gray_separate[i] == (active ? (value ^ 255) : 0x6d));
        }
    }

    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_FILTER_PASS");
    return 0;
}

static int rgb565_default_statistics(esp_vision_libs_context_t context)
{
    enum { width = 32, height = 16, stride = width * 2 + 5, byte_count = (height - 1) * stride + width * 2 };
    _Alignas(2) uint8_t storage[byte_count + 1];
    uint8_t *pixels = storage + 1;
    memset(storage, 0xa5, sizeof(storage));
    for (size_t y = 0; y < height; ++y) {
        for (size_t x = 0; x < width; ++x) {
            const uint16_t pixel = (uint16_t)((y * width + x) * 197) ^ (x % 2 ? 0xffff : 0);
            pixels[y * stride + 2 * x] = (uint8_t)pixel;
            pixels[y * stride + 2 * x + 1] = (uint8_t)(pixel >> 8);
        }
    }
    const esp_vision_libs_image_view_t image = {pixels, byte_count, width, height, stride, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_rect_t roi = {3, 1, width - 3, height - 1};
    const esp_vision_libs_histogram_config_t defaults = {.bin_count = {101, 256, 256}};
    // A single inclusive threshold counts every pixel once in the generic path.
    const esp_vision_libs_threshold_t all = {{0, -128, -128}, {100, 127, 127}};
    esp_vision_libs_histogram_config_t reference = defaults;
    reference.thresholds = (esp_vision_libs_thresholds_t) {
        &all, 1, false
    };

    static float expected[101 + 256 + 256], actual[101 + 256 + 256];
    esp_vision_libs_histogram_buffer_t expected_histogram = {0}, actual_histogram = {0};
    size_t offset = 0;
    for (size_t c = 0; c < 3; ++c) {
        expected_histogram.bins[c].items = expected + offset;
        expected_histogram.bins[c].capacity = defaults.bin_count[c];
        actual_histogram.bins[c].items = actual + offset;
        actual_histogram.bins[c].capacity = defaults.bin_count[c];
        offset += defaults.bin_count[c];
    }
    OK(esp_vision_libs_image_histogram(context, &image, &roi, &reference, &expected_histogram));

    esp_vision_libs_context_config_t limits = context_configuration();
    limits.workspace_internal_bytes = 3072;
    limits.workspace_psram_bytes = 0;
    esp_vision_libs_context_t bounded = NULL;
    OK(esp_vision_libs_context_create(&limits, &bounded));
    OK(esp_vision_libs_image_histogram(bounded, &image, &roi, &defaults, &actual_histogram));
    CHECK(actual_histogram.channels == ESP_VISION_LIBS_CHANNEL_LAB);
    for (size_t c = 0; c < 3; ++c) {
        CHECK(actual_histogram.bins[c].count == defaults.bin_count[c]);
        CHECK(memcmp(expected_histogram.bins[c].items, actual_histogram.bins[c].items,
                     defaults.bin_count[c] * sizeof(float)) == 0);
    }
    OK(esp_vision_libs_context_destroy(&bounded));

    esp_vision_libs_statistics_t expected_stats, actual_stats;
    OK(esp_vision_libs_image_statistics(context, &image, &roi, &reference, &expected_stats));
    OK(esp_vision_libs_image_statistics(NULL, &image, &roi, &defaults, &actual_stats));
    CHECK(actual_stats.channels == ESP_VISION_LIBS_CHANNEL_LAB);
    CHECK(memcmp(actual_stats.values, expected_stats.values, sizeof(actual_stats.values)) == 0);

    _Alignas(2) uint8_t packed[height][width * 2], previous[height][width * 2];
    uint8_t padded_previous[height][stride];
    for (size_t y = 0; y < height; ++y) {
        memcpy(packed[y], pixels + y * stride, sizeof(packed[y]));
        for (size_t i = 0; i < sizeof(previous[y]); ++i) {
            previous[y][i] = (uint8_t)(packed[y][i] ^ (i * 29 + y * 7));
        }
        memcpy(padded_previous[y], previous[y], sizeof(previous[y]));
        memset(padded_previous[y] + sizeof(previous[y]), 0x5a, stride - sizeof(previous[y]));
    }
    const esp_vision_libs_image_view_t tight = {packed, sizeof(packed), width, height, width * 2, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_image_view_t tight_previous = {previous, sizeof(previous), width, height, width * 2, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_image_view_t strided_previous = {padded_previous, sizeof(padded_previous), width, height, stride, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_threshold_t ranges[] = {
        {{1, -100, -128}, {80, 100, 115}},
        {{12, -50, -80}, {70, 60, 120}},
    };
    esp_vision_libs_histogram_config_t custom = {.bin_count = {17, 32, 31}, .difference = &tight_previous};
    // This context fits the old custom bins, but cannot allocate the native LAB counters.
    limits.workspace_internal_bytes = 2048;
    esp_vision_libs_context_t fallback = NULL;
    OK(esp_vision_libs_context_create(&limits, &fallback));
    for (size_t test = 0; test < 4; ++test) {
        custom.thresholds = (esp_vision_libs_thresholds_t) {
            test == 3 ? &all : ranges, test == 3 ? 1 : test ? 2 : 0, test >= 2,
        };
        custom.difference = &tight_previous;
        OK(esp_vision_libs_image_histogram(fallback, &tight, &roi, &custom, &expected_histogram));
        OK(esp_vision_libs_image_statistics(fallback, &tight, &roi, &custom, &expected_stats));
        custom.difference = &strided_previous;
        OK(esp_vision_libs_image_histogram(context, &image, &roi, &custom, &actual_histogram));
        for (size_t c = 0; c < 3; ++c) {
            CHECK(memcmp(expected_histogram.bins[c].items, actual_histogram.bins[c].items,
                         custom.bin_count[c] * sizeof(float)) == 0);
        }
        OK(esp_vision_libs_image_statistics(NULL, &image, &roi, &custom, &actual_stats));
        CHECK(actual_stats.channels == ESP_VISION_LIBS_CHANNEL_LAB);
        CHECK(memcmp(actual_stats.values, expected_stats.values, sizeof(actual_stats.values)) == 0);
    }
    OK(esp_vision_libs_context_destroy(&fallback));
    CHECK(storage[0] == 0xa5);
    for (size_t y = 0; y < height - 1; ++y) {
        for (size_t x = width * 2; x < stride; ++x) {
            CHECK(pixels[y * stride + x] == 0xa5);
        }
    }
    return 0;
}

int vision_libs_s2_statistics_contract(void)
{
    esp_vision_libs_context_t context = NULL;
    esp_vision_libs_context_config_t configuration = context_configuration();
    OK(esp_vision_libs_context_create(&configuration, &context));
    const uint8_t input[] = {0, 0, 255, 255};
    const esp_vision_libs_image_view_t image = {input, 4, 4, 1, 4, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_histogram_config_t config = {{NULL, 0, false}, {256, 0, 0}, NULL};
    float bins[256];
    esp_vision_libs_histogram_buffer_t histogram = {0};
    histogram.bins[0].items = bins;
    histogram.bins[0].capacity = 256;
    OK(esp_vision_libs_image_histogram(context, &image, NULL, &config, &histogram));
    CHECK(histogram.channels == ESP_VISION_LIBS_CHANNEL_GRAY && histogram.bin_count[0] == 256);
    CHECK(histogram.bins[0].count == 256 && histogram.bins[0].required_count == 256);
    for (size_t i = 0; i < 256; ++i) {
        CHECK(fabsf(bins[i] - (i == 0 || i == 255 ? 0.5f : 0.0f)) < 0.000001f);
    }
    histogram.bins[0].capacity = 255;
    CHECK(esp_vision_libs_image_histogram(context, &image, NULL, &config, &histogram) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(histogram.bins[0].count == 0 && histogram.bins[0].required_count == 256);
    histogram.bins[0].capacity = 256;
    OK(esp_vision_libs_image_histogram(context, &image, NULL, &config, &histogram));
    const esp_vision_libs_histogram_view_t view = {ESP_VISION_LIBS_CHANNEL_GRAY, {256, 0, 0}, {bins, NULL, NULL}};
    esp_vision_libs_channel_values_t percentile = {0};
    OK(esp_vision_libs_histogram_percentile(&view, 0.25f, &percentile));
    CHECK(percentile.values[0] == 0);
    OK(esp_vision_libs_histogram_percentile(&view, 0.75f, &percentile));
    CHECK(percentile.values[0] == 255);
    esp_vision_libs_statistics_t statistics = {0};
    OK(esp_vision_libs_image_statistics(context, &image, NULL, &config, &statistics));
    esp_vision_libs_statistics_t automatic;
    OK(esp_vision_libs_image_statistics(NULL, &image, NULL, &config, &automatic));
    CHECK(automatic.channels == statistics.channels &&
          memcmp(automatic.values, statistics.values, sizeof(automatic.values)) == 0);

    CHECK(statistics.channels == ESP_VISION_LIBS_CHANNEL_GRAY);
    CHECK(statistics.values[0].mean == 127 && statistics.values[0].stdev == 127);
    CHECK(statistics.values[0].min == 0 && statistics.values[0].max == 255);
    CHECK(statistics.values[0].median == 0 && statistics.values[0].mode == 0);
    CHECK(statistics.values[0].lower_quartile == 0 && statistics.values[0].upper_quartile == 255);
    memset(&statistics, 0, sizeof(statistics));
    OK(esp_vision_libs_histogram_statistics(&view, &statistics));
    CHECK(statistics.values[0].mean == 127 && statistics.values[0].stdev == 127);
    OK(esp_vision_libs_histogram_threshold(&view, &percentile));
    CHECK(percentile.values[0] == 0); /* First maximum of Otsu's plateau. */
    CHECK(esp_vision_libs_histogram_percentile(&view, NAN, &percentile) == ESP_VISION_LIBS_INVALID_ARGUMENT);

    const uint8_t current[] = {255, 30, 25, 0xa5, 0xa5, 0, 10, 100};
    const uint8_t previous[] = {0, 15,  5, 0xa5, 20, 25,  80};
    const esp_vision_libs_image_view_t padded = {current, sizeof(current), 3, 2, 5, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t other = {previous, sizeof(previous), 3, 2, 4, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_rect_t roi = {1, 0, 2, 2};
    const esp_vision_libs_threshold_t ranges[] = {{{15, 0, 0}, {20, 0, 0}}, {{20, 0, 0}, {20, 0, 0}}};
    const esp_vision_libs_histogram_config_t difference = {{ranges, 2, false}, {256, 0, 0}, &other};
    OK(esp_vision_libs_image_histogram(context, &padded, &roi, &difference, &histogram));
    for (size_t i = 0; i < 256; ++i) {
        CHECK(bins[i] == (i == 15 ? 2.0f / 6 : i == 20 ? 4.0f / 6 : 0.0f));
    }
    OK(esp_vision_libs_image_statistics(NULL, &padded, &roi, &difference, &automatic));
    OK(esp_vision_libs_histogram_statistics(&view, &statistics));
    CHECK(memcmp(automatic.values, statistics.values, sizeof(automatic.values)) == 0);

    const uint8_t tight_current[] = {255, 30, 25, 0, 10, 100};
    const uint8_t tight_previous[] = {0, 15, 5, 20, 25, 80};
    const esp_vision_libs_image_view_t tight = {tight_current, sizeof(tight_current), 3, 2, 3, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t tight_other = {tight_previous, sizeof(tight_previous), 3, 2, 3, ESP_VISION_LIBS_GRAY8};
    const size_t bucket_sizes[] = {2, 16, 64, 255, 256};
    esp_vision_libs_context_config_t tiny_config = context_configuration();
    tiny_config.workspace_internal_bytes = 512;
    tiny_config.workspace_psram_bytes = 0;
    esp_vision_libs_context_t tiny = NULL;
    OK(esp_vision_libs_context_create(&tiny_config, &tiny));
    for (size_t test = 0; test < sizeof(bucket_sizes) / sizeof(*bucket_sizes); ++test) {
        const size_t bucket_count = bucket_sizes[test];
        esp_vision_libs_histogram_config_t reduced = difference;
        reduced.bin_count[0] = bucket_count;
        float expected[256] = {0};
        const float mult = (bucket_count - 1) / 255.0f;
        expected[(size_t)roundf(15 * mult)] += 2;
        expected[(size_t)roundf(20 * mult)] += 4;
        esp_vision_libs_context_config_t exact_config = context_configuration();
        exact_config.workspace_psram_bytes = 0;
        OK(esp_vision_libs_image_histogram_workspace(&padded, &reduced, &exact_config.workspace_internal_bytes));
        esp_vision_libs_context_t exact = NULL;
        OK(esp_vision_libs_context_create(&exact_config, &exact));
        OK(esp_vision_libs_image_histogram(exact, &padded, &roi, &reduced, &histogram));
        OK(esp_vision_libs_context_destroy(&exact));
        for (size_t i = 0; i < bucket_count; ++i) {
            CHECK(bins[i] == expected[i] * (1.0f / 6));
        }
        if (bucket_count <= 64) {
            float fallback_bins[64];
            esp_vision_libs_histogram_buffer_t fallback = {.bins = {{.items = fallback_bins, .capacity = 64}}};
            reduced.difference = &tight_other;
            OK(esp_vision_libs_image_histogram(tiny, &tight, &roi, &reduced, &fallback));
            CHECK(memcmp(fallback_bins, bins, bucket_count * sizeof(float)) == 0);
        }
    }
    OK(esp_vision_libs_context_destroy(&tiny));

    CHECK(rgb565_default_statistics(context) == 0);
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_STATISTICS_PASS");
    return 0;
}

static int gray_multi_threshold_pack(void)
{
    enum { width = 321, height = 4, src_stride = 328, dst_stride = 46 };
    static const esp_vision_libs_threshold_t ranges[] = {
        {{0, 0, 0}, {191, 0, 0}}, {{32, 0, 0}, {220, 0, 0}}, {{1, 0, 0}, {0, 0, 0}},
    };
    uint8_t original[src_stride * height], aliased[sizeof(original)], expected[sizeof(original)];
    uint8_t output[dst_stride * height];
    for (size_t i = 0; i < sizeof(original); ++i) {
        original[i] = (uint8_t)(i * 71);
    }
    const esp_vision_libs_image_view_t source = {original, sizeof(original), width, height, src_stride, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_view_t same_source = source;
    same_source.data = aliased;
    esp_vision_libs_image_buffer_t separate = {output, sizeof(output), width, height, dst_stride, ESP_VISION_LIBS_GRAY1};
    esp_vision_libs_image_buffer_t compact = {aliased, sizeof(aliased), width, height, dst_stride, ESP_VISION_LIBS_GRAY1};
    for (unsigned count = 2; count <= 3; ++count) {
        for (unsigned invert = 0; invert <= 1; ++invert) {
            const esp_vision_libs_binary_config_t config = {{ranges, count, invert}, false, NULL};
            memcpy(aliased, original, sizeof(aliased));
            memcpy(expected, original, sizeof(expected));
            memcpy(output, original, sizeof(output));
            for (unsigned y = 0; y < height; ++y) {
                for (unsigned x = 0; x < width; ++x) {
                    const unsigned pixel = original[y * src_stride + x];
                    const bool inside = invert ? (count == 3 || pixel < 32 || pixel > 191) : pixel <= 220;
                    const unsigned bit = 1U << (x % 8);
                    uint8_t *byte = expected + y * dst_stride + x / 8;
                    *byte = (*byte & ~bit) | (inside ? bit : 0);
                }
            }
            OK(esp_vision_libs_image_binary(NULL, &source, NULL, &config, &separate));
            CHECK(memcmp(output, expected, sizeof(output)) == 0);
            OK(esp_vision_libs_image_binary(NULL, &same_source, NULL, &config, &compact));
            CHECK(memcmp(aliased, expected, sizeof(aliased)) == 0);
        }
    }
    return 0;
}

static int same_format_threshold(void)
{
    enum { width = 19, height = 17, stride = 21 };
    uint8_t input[height * stride], output[sizeof(input)];
    memset(input, 0x6d, sizeof(input));
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            input[y * stride + x] = (uint8_t)(x * 19 + y * 31);
        }
    }
    const esp_vision_libs_threshold_t items[2] = {{{23, 0, 0}, {108, 0, 0}}, {{84, 0, 0}, {166, 0, 0}}};
    const esp_vision_libs_image_view_t source = {input, sizeof(input), width, height, stride, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t destination = {output, sizeof(output), width, height, stride, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_rect_t roi = {1, 1, width - 2, height - 2};
    uint8_t mask_bytes[4 * height];
    memset(mask_bytes, 0x5a, sizeof(mask_bytes));
    const esp_vision_libs_image_view_t mask = {mask_bytes, sizeof(mask_bytes), width, height, 4, ESP_VISION_LIBS_GRAY1};
    for (unsigned options = 0; options < 32; ++options) {
        const bool invert = options & 1, zero = options & 2, use_mask = options & 4, crop = options & 8, alias = options & 16;
        esp_vision_libs_image_view_t actual_source = source;
        memset(output, 0xa5, sizeof(output));
        if (alias) {
            memcpy(output, input, sizeof(output));
            actual_source.data = output;
        }
        const esp_vision_libs_binary_config_t config = {{items, 2, invert}, zero, use_mask ? &mask : NULL};
        OK(esp_vision_libs_image_binary(NULL, &actual_source, crop ? &roi : NULL, &config, &destination));
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < stride; ++x) {
                const uint8_t value = input[y * stride + x];
                uint8_t expected = x < width || alias ? value : 0xa5;
                const bool inside = !crop || (x > 0 && x < width - 1 && y > 0 && y < height - 1);
                if (x < width && inside && (!use_mask || (0x5a & (1U << (x % 8))))) {
                    const bool first = value >= 23 && value <= 108;
                    const bool second = value >= 84 && value <= 166;
                    const bool match = (first != invert) || (second != invert);
                    expected = zero ? (match ? 0 : value) : (match ? 255 : 0);
                }
                CHECK(output[y * stride + x] == expected);
            }
        }
    }
    const uint8_t rgb[] = {0, 0, 255, 255, 0, 0};
    const esp_vision_libs_image_view_t color = {rgb, sizeof(rgb), 3, 1, 6, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_threshold_t lab = {{90, -10, -10}, {100, 10, 10}};
    const esp_vision_libs_binary_config_t config = {{&lab, 1, false}, false, NULL};
    esp_vision_libs_image_buffer_t color_output = {output, sizeof(output), 3, 1, 6, ESP_VISION_LIBS_RGB565_LE};
    OK(esp_vision_libs_image_binary(NULL, &color, NULL, &config, &color_output));
    CHECK(memcmp(output, rgb, sizeof(rgb)) == 0);
    uint8_t bits[] = {0xa5, 0x6d, 0x6d, 0x6d};
    const esp_vision_libs_image_view_t bitmap = {bits, sizeof(bits), 5, 1, 4, ESP_VISION_LIBS_GRAY1};
    const esp_vision_libs_threshold_t one = {{1, 0, 0}, {1, 0, 0}};
    const esp_vision_libs_binary_config_t clear_ones = {{&one, 1, false}, true, NULL};
    esp_vision_libs_image_buffer_t bitmap_output = {bits, sizeof(bits), 5, 1, 4, ESP_VISION_LIBS_GRAY1};
    OK(esp_vision_libs_image_binary(NULL, &bitmap, NULL, &clear_ones, &bitmap_output));
    CHECK(bits[0] == 0xa0 && bits[1] == 0x6d);
    return 0;
}

int vision_libs_s2_threshold_pack_contract(void)
{
    CHECK(same_format_threshold() == 0);
    CHECK(gray_multi_threshold_pack() == 0);
    static const uint32_t widths[] = {1, 4, 7, 8, 9, 15, 16, 17, 31, 32, 33, 319, 320, 321};
    static const esp_vision_libs_threshold_t ranges[] = {
        {{0, 0, 0}, {0, 0, 0}}, {{255, 0, 0}, {255, 0, 0}},
        {{0, 0, 0}, {255, 0, 0}}, {{100, 0, 0}, {200, 0, 0}},
    };
    uint8_t input[336 * 3], original[sizeof(input)], expected[sizeof(input)];
    uint8_t separate[48 * 3];
    for (size_t layout = 0; layout < sizeof(widths) / sizeof(widths[0]); ++layout) {
        const uint32_t width = widths[layout];
        const uint32_t height = width < 8 ? 2 : 3;
        const size_t packed_bytes = ((width + 31) / 32) * 4;
        const size_t dst_stride = packed_bytes + layout % 4;
        const size_t src_stride = (width > dst_stride ? width : dst_stride) + layout % 3;
        const size_t capacity = (height - 1) * dst_stride + packed_bytes;
        for (size_t i = 0; i < sizeof(original); ++i) {
            original[i] = i * 109 + (i >> 8);
        }
        const esp_vision_libs_image_view_t source = {
            input, (height - 1) * src_stride + width, width, height, src_stride, ESP_VISION_LIBS_GRAY8
        };
        esp_vision_libs_image_buffer_t aliased = {input, capacity, width, height, dst_stride, ESP_VISION_LIBS_GRAY1};
        esp_vision_libs_image_buffer_t output = {separate, capacity, width, height, dst_stride, ESP_VISION_LIBS_GRAY1};
        for (size_t r = 0; r < sizeof(ranges) / sizeof(ranges[0]); ++r) {
            for (unsigned invert = 0; invert <= 1; ++invert) {
                const esp_vision_libs_binary_config_t config = {{ranges + r, 1, invert}, false, NULL};
                memcpy(input, original, sizeof(input));
                memcpy(expected, original, sizeof(expected));
                memcpy(separate, original, sizeof(separate));
                for (uint32_t y = 0; y < height; ++y) {
                    for (uint32_t x = 0; x < width; ++x) {
                        const uint8_t pixel = original[y * src_stride + x];
                        const unsigned mask = 1U << (x % 8);
                        const bool inside = ranges[r].low[0] <= pixel && pixel <= ranges[r].high[0];
                        uint8_t *byte = expected + y * dst_stride + x / 8;
                        *byte = (*byte & ~mask) | (inside != (bool)invert ? mask : 0);
                    }
                }
                OK(esp_vision_libs_image_binary(NULL, &source, NULL, &config, &output));
                CHECK(memcmp(separate, expected, sizeof(separate)) == 0);
                CHECK(memcmp(input, original, sizeof(input)) == 0);
                --aliased.capacity_bytes;
                CHECK(esp_vision_libs_image_binary(NULL, &source, NULL, &config, &aliased) ==
                      ESP_VISION_LIBS_BUFFER_TOO_SMALL);
                ++aliased.capacity_bytes;
                aliased.data = input + 1;
                CHECK(esp_vision_libs_image_binary(NULL, &source, NULL, &config, &aliased) ==
                      ESP_VISION_LIBS_INVALID_ARGUMENT);
                aliased.data = input;
                CHECK(memcmp(input, original, sizeof(input)) == 0);
                OK(esp_vision_libs_image_binary(NULL, &source, NULL, &config, &aliased));
                CHECK(memcmp(input, expected, sizeof(input)) == 0);
            }
        }
    }

    /* An explicit full ROI selects the existing imlib backend as a
     * reference for multi-predicate RGB565 LAB packing and inversion. */
    esp_vision_libs_context_t context = NULL;
    const esp_vision_libs_context_config_t limits = context_configuration();
    OK(esp_vision_libs_context_create(&limits, &context));
    static const esp_vision_libs_threshold_t lab[] = {
        {{20, 20, -100}, {100, 127, 127}}, {{0, -128, -128}, {33, 127, 127}}, {{1, 0, 0}, {0, 0, 0}},
    };
    const esp_vision_libs_rect_t roi = {0, 0, 29, 3};
    for (size_t i = 0; i < sizeof(original); ++i) {
        original[i] = i * 73;
    }
    const esp_vision_libs_image_view_t rgb_source = {original, 174, 29, 3, 58, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_image_view_t rgb_alias_source = {input, 174, 29, 3, 58, ESP_VISION_LIBS_RGB565_LE};
    esp_vision_libs_image_buffer_t rgb_ref = {separate, 16, 29, 3, 6, ESP_VISION_LIBS_GRAY1};
    esp_vision_libs_image_buffer_t rgb_alias = {input, 16, 29, 3, 6, ESP_VISION_LIBS_GRAY1};
    for (size_t count = 0; count <= sizeof(lab) / sizeof(lab[0]); ++count) {
        for (unsigned invert = 0; invert <= 1; ++invert) {
            const esp_vision_libs_binary_config_t config = {{lab, count, invert}, false, NULL};
            memcpy(separate, original, sizeof(separate));
            memcpy(input, original, sizeof(input));
            OK(esp_vision_libs_image_binary(context, &rgb_source, &roi, &config, &rgb_ref));
            OK(esp_vision_libs_image_binary(NULL, &rgb_alias_source, NULL, &config, &rgb_alias));
            CHECK(memcmp(input, separate, sizeof(separate)) == 0);
            CHECK(memcmp(input + sizeof(separate), original + sizeof(separate), sizeof(input) - sizeof(separate)) == 0);
        }
    }

    uint8_t all_active[32];
    memset(all_active, UINT8_MAX, sizeof(all_active));
    uint8_t packed_word[4] = {0};
    const esp_vision_libs_image_view_t full_word = {all_active, sizeof(all_active), 32, 1, 32, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t word_output = {packed_word, sizeof(packed_word), 32, 1, 4, ESP_VISION_LIBS_GRAY1};
    const esp_vision_libs_rect_t word_roi = {0, 0, 32, 1};
    const esp_vision_libs_threshold_t white = {{255, 0, 0}, {255, 0, 0}};
    const esp_vision_libs_binary_config_t set_white = {{&white, 1, false}, false, NULL};
    OK(esp_vision_libs_image_binary(context, &full_word, &word_roi, &set_white, &word_output));
    for (size_t i = 0; i < sizeof(packed_word); ++i) {
        CHECK(packed_word[i] == UINT8_MAX);
    }
    OK(esp_vision_libs_context_destroy(&context));

    puts("VISION_LIBS_S2_THRESHOLD_PACK_PASS");
    return 0;
}

int vision_libs_s2_threshold_count_contract(void)
{
    esp_vision_libs_context_t context = NULL;
    esp_vision_libs_context_config_t limits = context_configuration();
    OK(esp_vision_libs_context_create(&limits, &context));
    uint8_t input[] = {0, 255}, output[2] = {17, 17};
    const esp_vision_libs_image_view_t image = {input, 2, 2, 1, 2, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t destination = {output, 2, 2, 1, 2, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_threshold_t items[33];
    for (size_t i = 0; i < 33; ++i) {
        items[i] = (esp_vision_libs_threshold_t) {
            {1, 0, 0}, {0, 0, 0}
        };
    }
    items[32] = (esp_vision_libs_threshold_t) {
        {255, 0, 0}, {255, 0, 0}
    };
    esp_vision_libs_binary_config_t binary = {{items, 33, false}, false, NULL};
    OK(esp_vision_libs_image_binary(context, &image, NULL, &binary, &destination));
    CHECK(output[0] == 0 && output[1] == 255); /* Only the 33rd predicate matches. */
    for (size_t i = 0; i < 32; ++i) {
        items[i] = (esp_vision_libs_threshold_t) {
            {0, 0, 0}, {0, 0, 0}
        };
    }
    float bins[256];
    esp_vision_libs_histogram_config_t histogram_config = {{items, 33, false}, {256, 0, 0}, NULL};
    esp_vision_libs_histogram_buffer_t histogram = {0};
    histogram.bins[0].items = bins;
    histogram.bins[0].capacity = 256;
    OK(esp_vision_libs_image_histogram(context, &image, NULL, &histogram_config, &histogram));
    CHECK(fabsf(bins[0] - 32.0f / 33.0f) < 0.000001f);
    CHECK(fabsf(bins[255] - 1.0f / 33.0f) < 0.000001f); /* No deduplication. */
    uint8_t line_pixels[64] = {0};
    for (size_t y = 0; y < 8; ++y) {
        line_pixels[y * 8 + 3] = 255;
    }
    const esp_vision_libs_image_view_t line_image = {line_pixels, 64, 8, 8, 8, ESP_VISION_LIBS_GRAY8};
    for (size_t i = 0; i < 33; ++i) {
        items[i] = items[32];
    }
    esp_vision_libs_regression_config_t regression = {{items, 33, false}, 1, 1, 0, 200, false};
    for (unsigned robust = 0; robust < 2; ++robust) {
        esp_vision_libs_regression_result_t line = {0};
        regression.robust = robust != 0;
        OK(esp_vision_libs_image_regression(context, &line_image, NULL, &regression, &line));
        CHECK(line.valid && line.line.segment.p1.x == 3 && line.line.segment.p2.x == 3);
        /* Eight pixels alone cannot meet the 200-contribution threshold. */
    }
    binary.thresholds.count = SIZE_MAX;
    CHECK(esp_vision_libs_image_binary(context, &image, NULL, &binary, &destination) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    binary.thresholds.count = 33;
    OK(esp_vision_libs_context_destroy(&context));
    limits.workspace_internal_bytes = 16;
    limits.workspace_psram_bytes = 0;
    limits.persistent_psram_limit = limits.total_peak_psram_limit = 0;
    limits.allow_psram_fallback_to_internal = false;
    OK(esp_vision_libs_context_create(&limits, &context));
    OK(esp_vision_libs_image_binary(context, &image, NULL, &binary, &destination));
    CHECK(memcmp(input, output, 2) == 0);
    OK(esp_vision_libs_image_copy(context, &image, &destination));
    CHECK(memcmp(input, output, 2) == 0);
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_THRESHOLD_COUNT_PASS");
    return 0;
}

int vision_libs_s2_math_contract(void)
{
    esp_vision_libs_context_t context = NULL;
    esp_vision_libs_context_config_t config = context_configuration();
    OK(esp_vision_libs_context_create(&config, &context));
    const uint8_t a[] = {0, 15, 128, 250}, b[] = {255, 240, 128, 10};
    uint8_t output[6];
    const esp_vision_libs_image_view_t source = {a, 4, 4, 1, 4, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t other = {b, 4, 4, 1, 4, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t destination = {output + 1, 4, 4, 1, 4, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_operand_t operand = {ESP_VISION_LIBS_OPERAND_IMAGE, &other, {0, 0, 0}};
    esp_vision_libs_math_config_t operation = {0};
    operation.transform = identity_transform();
    typedef esp_vision_libs_status_t (*math_fn)(esp_vision_libs_context_t, const esp_vision_libs_image_view_t *,
                                                const esp_vision_libs_operand_t *, const esp_vision_libs_math_config_t *,
                                                esp_vision_libs_image_buffer_t *);
    const math_fn functions[] = {esp_vision_libs_image_and, esp_vision_libs_image_nand,
                                 esp_vision_libs_image_or, esp_vision_libs_image_nor, esp_vision_libs_image_xor,
                                 esp_vision_libs_image_xnor, esp_vision_libs_image_add, esp_vision_libs_image_sub,
                                 esp_vision_libs_image_rsub, esp_vision_libs_image_min, esp_vision_libs_image_max,
                                 esp_vision_libs_image_difference
                                };
    /* Bitwise truth tables and saturating unsigned arithmetic, independent of
     * the implementation's row callback dispatch. */
    const uint8_t expected[][4] = {
        {0, 0, 128, 10}, {255, 255, 127, 245}, {255, 255, 128, 250},
        {0, 0, 127, 5}, {255, 255, 0, 240}, {0, 0, 255, 15},
        {255, 255, 255, 255}, {0, 0, 0, 240}, {255, 225, 0, 0},
        {0, 15, 128, 10}, {255, 240, 128, 250}, {255, 225, 0, 240}
    };
    for (size_t i = 0; i < sizeof(functions) / sizeof(functions[0]); ++i) {
        memset(output, 0xa5, sizeof(output));
        OK(functions[i](context, &source, &operand, &operation, &destination));
        CHECK(output[0] == 0xa5 && output[5] == 0xa5);
        CHECK(memcmp(output + 1, expected[i], 4) == 0);
    }

    /* A neutral RGB8 scalar must stay an exact GRAY8 value through every
     * arithmetic and bitwise operand path; RGB565 intermediates lose precision. */
    const uint8_t scalar_source[] = {255, 255, 0, 0, 0, 0, 0, 255, 0, 255, 0, 0};
    const bool scalar_inverts[] = {false, true, false, true, false, true,
                                   false, true, false, false, false, false
                                  };
    uint8_t scalar_pixel = 0;
    uint8_t scalar_result = 0;
    const esp_vision_libs_image_view_t scalar_image = {
        &scalar_pixel, 1, 1, 1, 1, ESP_VISION_LIBS_GRAY8
    };
    esp_vision_libs_image_buffer_t scalar_destination = {
        &scalar_result, 1, 1, 1, 1, ESP_VISION_LIBS_GRAY8
    };
    for (unsigned value = 0; value < 256; ++value) {
        const esp_vision_libs_operand_t scalar_operand = {
            ESP_VISION_LIBS_OPERAND_COLOR, NULL, {(uint8_t)value, (uint8_t)value, (uint8_t)value}
        };
        for (size_t i = 0; i < sizeof(functions) / sizeof(functions[0]); ++i) {
            scalar_pixel = scalar_source[i];
            const uint8_t expected_scalar = scalar_inverts[i] ? (uint8_t)(255 - value) : (uint8_t)value;
            OK(functions[i](context, &scalar_image, &scalar_operand, &operation, &scalar_destination));
            CHECK(scalar_result == expected_scalar);
        }
    }

    /* Exercise the direct path with different strides, an odd width and
     * writable padding after each row. */
    const uint8_t gray_left[10] = {10, 150, 250, 0xa5, 0xa5, 250, 30, 100, 0xa5, 0xa5};
    const uint8_t gray_right[8] = {30, 150, 10, 0x5a, 10, 30, 100, 0x5a};
    uint8_t gray_output[12];
    memset(gray_output, 0x7c, sizeof(gray_output));
    esp_vision_libs_image_view_t lhs = {gray_left, sizeof(gray_left), 3, 2, 5, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_view_t rhs = {gray_right, sizeof(gray_right), 3, 2, 4, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t result = {gray_output, sizeof(gray_output), 3, 2, 6, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_operand_t padded_operand = {ESP_VISION_LIBS_OPERAND_IMAGE, &rhs, {0, 0, 0}};
    OK(esp_vision_libs_image_add(context, &lhs, &padded_operand, &operation, &result));
    const uint8_t padded_sum[] = {40, 255, 255, 0x7c, 0x7c, 0x7c, 255, 60, 200, 0x7c, 0x7c, 0x7c};
    CHECK(memcmp(gray_output, padded_sum, sizeof(gray_output)) == 0);

    const uint8_t masked_pixels[10] = {0, 255, 127, 0xa5, 0xa5, 128, 0, 255, 0xa5, 0xa5};
    const esp_vision_libs_image_view_t mask = {masked_pixels, sizeof(masked_pixels), 3, 2, 5, ESP_VISION_LIBS_GRAY8};
    uint8_t masked_left[17], masked_right[17], masked_output[17], reference[17], alias[17];
    for (size_t pixel = 0; pixel < sizeof(masked_left); ++pixel) {
        masked_left[pixel] = (uint8_t)(31 + 103 * pixel);
        masked_right[pixel] = (uint8_t)(172 + 21 * pixel);
    }
    for (unsigned bytes = 1; bytes <= 2; ++bytes) {
        const esp_vision_libs_pixel_format_t format = bytes == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE;
        lhs = (esp_vision_libs_image_view_t) {
            masked_left + 1, 16, 3, 2, 8, format
        };
        rhs = (esp_vision_libs_image_view_t) {
            masked_right + 1, 16, 3, 2, 8, format
        };
        result = (esp_vision_libs_image_buffer_t) {
            masked_output + 1, 16, 3, 2, 8, format
        };
        esp_vision_libs_image_buffer_t staged = result;
        staged.data = reference + 1;
        for (size_t i = 0; i < sizeof(functions) / sizeof(*functions); ++i) {
            memset(reference, 0xa5, sizeof(reference));
            memset(masked_output, 0xa5, sizeof(masked_output));
            operation.transform.mask = &mask;
            operation.transform.interpolation = ESP_VISION_LIBS_BILINEAR;
            OK(functions[i](context, &lhs, &padded_operand, &operation, &staged));
            operation.transform.interpolation = ESP_VISION_LIBS_NEAREST;
            OK(functions[i](NULL, &lhs, &padded_operand, &operation, &result));
            CHECK(memcmp(masked_output, reference, sizeof(reference)) == 0);
            memcpy(alias, masked_left, sizeof(alias));
            esp_vision_libs_image_view_t aliased_input = lhs;
            esp_vision_libs_image_buffer_t aliased_output = result;
            aliased_input.data = aliased_output.data = alias + 1;
            OK(functions[i](NULL, &aliased_input, &padded_operand, &operation, &aliased_output));
            for (size_t byte = 0; byte < sizeof(alias); ++byte) {
                const bool pixel = byte && (byte - 1) % 8 < 3 * bytes;
                CHECK(alias[byte] == (pixel ? reference[byte] : masked_left[byte]));
            }
        }
    }

    const uint8_t gray[22] = {0, 80, 155, 156, 76, 100, 5, 155, 81, 0, 0,
                              250, 99, 255, 160, 2, 155, 81, 0, 3, 0, 0
                             };
    uint8_t bitmap[16];
    const esp_vision_libs_image_view_t gray_view = {gray, sizeof(gray), 9, 2, 11, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t bits = {bitmap, sizeof(bitmap), 9, 2, 8, ESP_VISION_LIBS_GRAY1};
    const esp_vision_libs_threshold_t band = {{80, 0, 0}, {155, 0, 0}};
    esp_vision_libs_binary_config_t binary = {.thresholds = {&band, 1, false}};
    for (unsigned invert = 0; invert < 2; ++invert) {
        memset(bitmap, 0xa5, sizeof(bitmap));
        binary.thresholds.invert = invert;
        OK(esp_vision_libs_image_binary(context, &gray_view, NULL, &binary, &bits));
        CHECK(bitmap[0] == (0xa6 ^ (invert ? 0xff : 0)));
        CHECK(bitmap[1] == (0xa5 ^ invert));
        CHECK(bitmap[8] == (0x62 ^ (invert ? 0xff : 0)));
        CHECK(bitmap[9] == (0xa4 ^ invert));
        for (size_t i = 2; i < 8; ++i) {
            CHECK(bitmap[i] == 0xa5 && bitmap[i + 8] == 0xa5);
        }
    }
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_MATH_PASS");
    return 0;
}

int vision_libs_s2_draw_contract(void)
{
    esp_vision_libs_context_t context = NULL;
    esp_vision_libs_context_config_t config = context_configuration();
    OK(esp_vision_libs_context_create(&config, &context));
    uint8_t pixels[25];
    esp_vision_libs_image_buffer_t image = {pixels, 25, 5, 5, 5, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_color_t black = {0, 0, 0}, white = {255, 255, 255};
    const esp_vision_libs_mask_config_t no_mask = {NULL};
    esp_vision_libs_draw_config_t style = {white, 1, false};
    OK(esp_vision_libs_draw_clear(context, &image, black, &no_mask));
    const esp_vision_libs_segment_t line = {{0, 2}, {4, 2}};
    OK(esp_vision_libs_draw_line(context, &image, &line, &style));
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 5; ++x) {
            CHECK(pixels[y * 5 + x] == (y == 2 ? 255 : 0));
        }
    }
    OK(esp_vision_libs_draw_clear(context, &image, black, &no_mask));
    const esp_vision_libs_rect_t rectangle = {1, 1, 3, 3};
    style.fill = true;
    OK(esp_vision_libs_draw_rectangle(context, &image, &rectangle, &style));
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 5; ++x) {
            CHECK(pixels[y * 5 + x] == (x >= 1 && x <= 3 && y >= 1 && y <= 3 ? 255 : 0));
        }
    }
    OK(esp_vision_libs_draw_clear(context, &image, white, &no_mask));
    OK(esp_vision_libs_image_mask_rectangle(context, &image, &rectangle));
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 5; ++x) {
            CHECK(pixels[y * 5 + x] == (x >= 1 && x <= 3 && y >= 1 && y <= 3 ? 255 : 0));
        }
    }

    uint8_t grayscale_pixels[256] = {0};
    image = (esp_vision_libs_image_buffer_t) {
        grayscale_pixels, sizeof(grayscale_pixels), 256, 1, 256, ESP_VISION_LIBS_GRAY8
    };
    style.fill = false;
    for (int value = 0; value < 256; ++value) {
        style.color = (esp_vision_libs_color_t) {
            (uint8_t)value, (uint8_t)value, (uint8_t)value
        };
        const esp_vision_libs_segment_t point = {{value, 0}, {value, 0}};
        OK(esp_vision_libs_draw_line(context, &image, &point, &style));
    }
    for (int value = 0; value < 256; ++value) {
        CHECK(grayscale_pixels[value] == (uint8_t)value);
    }

    uint8_t binary_pixels[4] = {0};
    image = (esp_vision_libs_image_buffer_t) {
        binary_pixels, sizeof(binary_pixels), 1, 1, sizeof(binary_pixels), ESP_VISION_LIBS_GRAY1
    };
    const esp_vision_libs_image_view_t binary_view = {
        binary_pixels, sizeof(binary_pixels), 1, 1, sizeof(binary_pixels), ESP_VISION_LIBS_GRAY1
    };
    esp_vision_libs_pixel_t binary_pixel = {0};
    for (int value = 0; value < 256; ++value) {
        const esp_vision_libs_color_t color = {(uint8_t)value, (uint8_t)value, (uint8_t)value};
        OK(esp_vision_libs_draw_clear(context, &image, color, &no_mask));
        OK(esp_vision_libs_image_get_pixel(&binary_view, 0, 0, &binary_pixel));
        CHECK(binary_pixel.native_value == (value > 127 ? 1u : 0u));
    }

    uint8_t binary_line_pixels[32] = {0};
    image = (esp_vision_libs_image_buffer_t) {
        binary_line_pixels, sizeof(binary_line_pixels), 256, 1, sizeof(binary_line_pixels), ESP_VISION_LIBS_GRAY1
    };
    const esp_vision_libs_image_view_t binary_line_view = {
        binary_line_pixels, sizeof(binary_line_pixels), 256, 1, sizeof(binary_line_pixels), ESP_VISION_LIBS_GRAY1
    };
    for (int value = 0; value < 256; ++value) {
        style.color = (esp_vision_libs_color_t) {
            (uint8_t)value, (uint8_t)value, (uint8_t)value
        };
        const esp_vision_libs_segment_t point = {{value, 0}, {value, 0}};
        OK(esp_vision_libs_draw_line(context, &image, &point, &style));
    }
    for (int value = 0; value < 256; ++value) {
        OK(esp_vision_libs_image_get_pixel(&binary_line_view, value, 0, &binary_pixel));
        CHECK(binary_pixel.native_value == (value > 127 ? 1u : 0u));
    }

    uint8_t binary_source_data[4] = {0}, binary_output_data[4] = {0};
    const esp_vision_libs_image_view_t binary_source = {
        binary_source_data, sizeof(binary_source_data), 1, 1, sizeof(binary_source_data), ESP_VISION_LIBS_GRAY1
    };
    esp_vision_libs_image_buffer_t binary_output = {
        binary_output_data, sizeof(binary_output_data), 1, 1, sizeof(binary_output_data), ESP_VISION_LIBS_GRAY1
    };
    const esp_vision_libs_image_view_t binary_result_view = {
        binary_output_data, sizeof(binary_output_data), 1, 1, sizeof(binary_output_data), ESP_VISION_LIBS_GRAY1
    };
    esp_vision_libs_math_config_t scalar_math = {0};
    scalar_math.transform = identity_transform();
    for (int value = 0; value < 256; ++value) {
        const esp_vision_libs_operand_t scalar_operand = {
            ESP_VISION_LIBS_OPERAND_COLOR, NULL, {(uint8_t)value, (uint8_t)value, (uint8_t)value}
        };
        OK(esp_vision_libs_image_or(context, &binary_source, &scalar_operand, &scalar_math, &binary_output));
        OK(esp_vision_libs_image_get_pixel(&binary_result_view, 0, 0, &binary_pixel));
        CHECK(binary_pixel.native_value == (value > 127 ? 1u : 0u));
    }
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_DRAW_PASS");
    return 0;
}

int vision_libs_s2_workspace_contract(void)
{
    esp_vision_libs_context_t context = NULL;
    esp_vision_libs_context_config_t config = context_configuration();
    config.workspace_internal_bytes = 16;
    config.workspace_psram_bytes = 0;
    config.persistent_psram_limit = 0;
    config.total_peak_psram_limit = 0;
    config.allow_psram_fallback_to_internal = false;
    OK(esp_vision_libs_context_create(&config, &context));
    uint8_t input[64] = {0}, output[64];
    const esp_vision_libs_image_view_t source = {input, 64, 8, 8, 8, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_image_buffer_t destination = {output, 64, 8, 8, 8, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_filter_config_t filter = {0};
    filter.radius = 1;
    esp_vision_libs_memory_info_t before = {0}, after = {0};
    OK(esp_vision_libs_context_get_memory_info(context, &before));
    OK(esp_vision_libs_image_mean(context, &source, NULL, &filter, &destination));
    CHECK(memcmp(input, output, sizeof(input)) == 0);
    filter.radius = 2;
    memset(output, 0xa5, sizeof(output));
    OK(esp_vision_libs_image_mean(context, &source, NULL, &filter, &destination));
    CHECK(memcmp(input, output, sizeof(input)) == 0);

    const uint8_t original[64] = {[36] = 250};
    memcpy(input, original, sizeof(input));
    esp_vision_libs_image_buffer_t in_place = {input, 64, 8, 8, 8, ESP_VISION_LIBS_GRAY8};
    for (int attempt = 0; attempt < 20; ++attempt) {
        // Radius two needs three pending rows when the input and output share storage.
        filter.radius = 2;
        CHECK(esp_vision_libs_image_mean(context, &source, NULL, &filter, &in_place) == ESP_VISION_LIBS_NO_MEMORY);
        CHECK(memcmp(input, original, sizeof(input)) == 0);
        // Radius three still needs the staged backend even with a separate output.
        filter.radius = 3;
        CHECK(esp_vision_libs_image_mean(context, &source, NULL, &filter, &destination) == ESP_VISION_LIBS_NO_MEMORY);
        OK(esp_vision_libs_context_get_memory_info(context, &after));
        CHECK(after.owned_internal_current == before.owned_internal_current);
        CHECK(after.owned_psram_current == before.owned_psram_current);
        OK(esp_vision_libs_image_copy(context, &source, &destination));
        CHECK(memcmp(input, output, sizeof(input)) == 0);
    }
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_WORKSPACE_PASS");
    return 0;
}

int vision_libs_s2_rgb888_draw_contract(void)
{
    esp_vision_libs_context_t context = NULL;
    const esp_vision_libs_context_config_t limits = context_configuration();
    OK(esp_vision_libs_context_create(&limits, &context));
    const uint8_t gray = 128;
    const esp_vision_libs_image_view_t source = {&gray, 1, 1, 1, 1, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_operand_t operand = {ESP_VISION_LIBS_OPERAND_IMAGE, &source, {0, 0, 0}};
    const uint8_t original[9] = {17, 19, 23, 41, 43, 47, 101, 103, 107};
    uint8_t pixels[9];
    uint16_t palette[256] = {0};
    uint8_t alpha_palette[256];
    palette[128] = 0xf800;
    memset(alpha_palette, 255, sizeof(alpha_palette));
    esp_vision_libs_image_buffer_t destination = {pixels, sizeof(pixels), 3, 1, 9, ESP_VISION_LIBS_RGB888};
    esp_vision_libs_transform_config_t config = identity_transform();
    config.black_background = false;
    config.color_palette = palette;
    config.color_palette_count = 256;
    const esp_vision_libs_point_t position = {1, 0};
    memcpy(pixels, original, sizeof(pixels));
    config.alpha = 0;
    OK(esp_vision_libs_draw_image(context, &destination, &operand, position, NULL, &config));
    CHECK(memcmp(pixels, original, sizeof(pixels)) == 0);
    config.alpha = 255;
    OK(esp_vision_libs_draw_image(context, &destination, &operand, position, NULL, &config));
    CHECK(memcmp(pixels, original, 3) == 0 && memcmp(pixels + 6, original + 6, 3) == 0);
    CHECK(pixels[3] == 255 && pixels[4] == 0 && pixels[5] == 0);
    memcpy(pixels, original, sizeof(pixels));
    config.alpha_palette = alpha_palette;
    config.alpha_palette_count = 256;
    alpha_palette[128] = 0;
    OK(esp_vision_libs_draw_image(context, &destination, &operand, position, NULL, &config));
    CHECK(memcmp(pixels, original, sizeof(pixels)) == 0);
    alpha_palette[128] = 255;
    OK(esp_vision_libs_draw_image(context, &destination, &operand, position, NULL, &config));
    CHECK(memcmp(pixels, original, 3) == 0 && memcmp(pixels + 6, original + 6, 3) == 0);
    CHECK(pixels[3] == 255 && pixels[4] == 0 && pixels[5] == 0);
    /* Alpha belongs to a source pixel; RGB channels cannot use distinct
     * palette entries. Opaque RGB888 preserves all eight bits per channel. */
    uint8_t rgb[] = {64, 128, 192}, rgb_output[3] = {0};
    const esp_vision_libs_image_view_t rgb_source = {rgb, 3, 1, 1, 3, ESP_VISION_LIBS_RGB888};
    esp_vision_libs_image_buffer_t rgb_destination = {rgb_output, 3, 1, 1, 3, ESP_VISION_LIBS_RGB888};
    config = identity_transform();
    config.alpha_palette = alpha_palette;
    config.alpha_palette_count = 256;
    memset(alpha_palette, 255, sizeof(alpha_palette));
    alpha_palette[64] = alpha_palette[192] = 0;
    OK(esp_vision_libs_image_transform(context, &rgb_source, NULL, &config, &rgb_destination));
    CHECK(memcmp(rgb, rgb_output, 3) == 0);
    rgb[0] = 17; rgb[1] = 35; rgb[2] = 69;
    memset(alpha_palette, 255, sizeof(alpha_palette));
    memset(rgb_output, 0, sizeof(rgb_output));
    const esp_vision_libs_operand_t rgb_operand = {ESP_VISION_LIBS_OPERAND_IMAGE, &rgb_source, {0, 0, 0}};
    OK(esp_vision_libs_draw_image(context, &rgb_destination, &rgb_operand, (esp_vision_libs_point_t) {
        0, 0
    }, NULL, &config));
    CHECK(memcmp(rgb, rgb_output, 3) == 0);
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_RGB888_DRAW_PASS");
    return 0;
}
