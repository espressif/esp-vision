/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_vision_libs.h"
#include "esp_heap_caps.h"
#include "soc/soc_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#if SOC_AHB_GDMA_SUPPORTED
#include "esp_async_memcpy.h"
#endif
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "esp_cpu.h"
#include "freertos/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("OP_FAIL %d\n", __LINE__); abort(); } } while (0)
enum { W = 159, H = 120, N = W * H, RUNS = 5 };
#ifdef OP_TRACE
unsigned op_us[3];
#endif

static void filters(esp_vision_libs_context_t ctx, uint8_t *mem)
{
    const int32_t kernel[] = {-1, 0, 1, -2, 0, 2, -1, 0, 1};
    const esp_vision_libs_convolve_config_t conv = {
        .common.radius = 1, .kernel = kernel, .kernel_count = 9, .multiplier = 1,
    };
    const esp_vision_libs_gaussian_config_t gaussian = {.common.radius = 1, .multiplier = 0.0625f};
    const esp_vision_libs_morphology_config_t morph = {.radius = 1, .threshold = 8};
    for (int bpp = 1; bpp <= 2; ++bpp) {
        const size_t size = N * bpp;
        esp_vision_libs_image_buffer_t dst = {mem, size, W, H, W * bpp, bpp == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE};
        const esp_vision_libs_image_view_t src = {mem, size, W, H, W * bpp, dst.format};
        for (int j = 0; j < (bpp == 1 ? 10 : 4); ++j) {
            const esp_vision_libs_filter_config_t mean = {.radius = 1};
            const esp_vision_libs_edges_config_t edge = {
                .method = ESP_VISION_LIBS_EDGE_CANNY, .low_threshold = j == 6 ? 0 : j == 7 ? 255 : 100,
                .high_threshold = j == 6 ? 0 : j == 7 ? 255 : 200,
            };
            for (int i = -1; i < RUNS; ++i) {
                for (unsigned k = 0; k < size; ++k) {
                    mem[k] = j == 5 ? 0 : j == 8 ? (k % W < 80 ? 255 : 0) :
                             j == 9 ? (k * 73 + (k >> 3) * 11) & 255 : k & 255;
                }
                unsigned start = esp_timer_get_time();
                if (j == 0) {
                    CHECK(!esp_vision_libs_image_mean(ctx, &src, NULL, &mean, &dst));
                } else if (j == 1) {
                    CHECK(!esp_vision_libs_image_convolve(ctx, &src, NULL, &conv, &dst));
                } else if (j == 2) {
                    CHECK(!esp_vision_libs_image_gaussian(ctx, &src, NULL, &gaussian, &dst));
                } else if (j == 3) {
                    CHECK(!esp_vision_libs_image_erode(ctx, &src, NULL, &morph, &dst));
                } else {
                    CHECK(!esp_vision_libs_image_edges(ctx, &src, NULL, &edge, &dst));
                }
                unsigned elapsed = (unsigned)esp_timer_get_time() - start;
                printf("FILTER %d %d %d %u %08x\n", bpp, j, i, elapsed, (unsigned)esp_rom_crc32_le(0, mem, size));
#ifdef OP_TRACE
                if (j >= 4) {
                    printf("CANNY %d %d %u %u %u\n", j, i, op_us[0], op_us[1], op_us[2]);
                }
#endif
            }
        }
    }
}

static void drawing(esp_vision_libs_context_t ctx, uint8_t *mem)
{
    enum { WIDTH = 127, HEIGHT = 55, PIXELS = WIDTH * HEIGHT };
    const esp_vision_libs_color_t black = {0, 0, 0};
    const esp_vision_libs_draw_config_t style = {.color = black, .thickness = 1};
    const esp_vision_libs_circle_geometry_t circle = {60, 26, 23};
    uint8_t *mask = mem + PIXELS * 2;
    const esp_vision_libs_image_view_t view = {mask, PIXELS, WIDTH, HEIGHT, WIDTH, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_mask_config_t selected = {&view};
    for (int bpp = 1; bpp <= 2; ++bpp) {
        const size_t size = PIXELS * bpp;
        esp_vision_libs_image_buffer_t dst = {mem, size, WIDTH, HEIGHT, WIDTH * bpp, bpp == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE};
        for (int j = 0; j < 10; ++j) {
            const esp_vision_libs_segment_t segment = {{125, 30}, {j == 1 ? 125 : 0, j == 0 ? 30 : 1}};
            esp_vision_libs_draw_config_t cfg = style;
            cfg.fill = j == 4;
            for (int k = 0; k < PIXELS; ++k) {
                mask[k] = j == 5 ? 127 : j == 6 ? 128 : j == 7 ? (k & 1) * 255 :
                          j == 8 ? ((k / 48) & 1) * 255 : (k * 73 + k / 7) & 255;
            }
            for (int i = -1; i < RUNS; ++i) {
                memset(mem, 255, size);
                unsigned start = esp_timer_get_time();
                if (j < 3) {
                    CHECK(!esp_vision_libs_draw_line(ctx, &dst, &segment, &cfg));
                } else if (j < 5) {
                    CHECK(!esp_vision_libs_draw_circle(ctx, &dst, &circle, &cfg));
                } else {
                    CHECK(!esp_vision_libs_draw_clear(ctx, &dst, black, &selected));
                }
                const unsigned elapsed = (unsigned)esp_timer_get_time() - start;
                if (j >= 5) {
                    for (int k = 0; k < PIXELS * bpp; ++k) {
                        CHECK(mem[k] == (mask[k / bpp] >= 128 ? 0 : 255));
                    }
                }
                printf("DRAW %d %d %d %u %08x\n", bpp, j, i, elapsed, (unsigned)esp_rom_crc32_le(0, mem, size));
            }
        }
    }
}

typedef union {
    esp_vision_libs_qrcode_t qr;
    esp_vision_libs_apriltag_t tag;
    esp_vision_libs_barcode_t bar;
    esp_vision_libs_rectangle_t rects[2];
} result_t;

typedef struct {
    result_t item;
    uint8_t payload[64];
    unsigned calls;
} storage_t;

static esp_vision_libs_status_t reserve(void *user, size_t bytes, size_t alignment, size_t payload,
                                        esp_vision_libs_result_storage_t *out)
{
    storage_t *storage = user;
    CHECK(++storage->calls == 1 && bytes <= sizeof(storage->item) && payload <= sizeof(storage->payload));
    CHECK(alignment && (uintptr_t)&storage->item % alignment == 0);
    if (bytes) {
        out->items = &storage->item;
        out->items_capacity_bytes = sizeof(storage->item);
    }
    if (payload) {
        out->payload = storage->payload;
        out->payload_capacity_bytes = sizeof(storage->payload);
    }
    return ESP_VISION_LIBS_OK;
}

static void detection(uint8_t *mem, int kind, int positive)
{
    static const struct pattern {
        int w, h, x, y, dx, dy, columns;
        const char *bits;
    } patterns[] = {
#include "patterns.h"
    };
    const struct pattern p = patterns[kind];
    const int size = p.w * p.h;
    CHECK(size <= 2 * N);
    const esp_vision_libs_context_config_t limits = {
        .workspace_psram_bytes = kind == 2 ? 0 : size * 4 + 512 * 1024,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t ctx = NULL;
    CHECK(!esp_vision_libs_context_create(&limits, &ctx));
    memset(mem, kind == 3 ? 0 : 255, size);
    for (int k = 0; positive && p.bits[k]; ++k) {
        if (p.bits[k] == '1') {
            for (int j = 0; j < p.dy; ++j) {
                const int pos = (p.y + (k / p.columns) * p.dy + j) * p.w + p.x + (k % p.columns) * p.dx;
                CHECK(pos + p.dx <= size);
                memset(mem + pos, kind == 3 ? 255 : 0, p.dx);
            }
        }
    }
    const uint32_t crc = esp_rom_crc32_le(0, mem, size);
    const esp_vision_libs_image_view_t src = {mem, size, p.w, p.h, p.w, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_rect_t roi = {0, 0, p.w, p.h};
    const esp_vision_libs_codes_config_t cfg = {SIZE_MAX, SIZE_MAX};
    const esp_vision_libs_apriltags_config_t tags = {.families = ESP_VISION_LIBS_TAG16H5, .max_results = SIZE_MAX};
    for (int i = -1; i < RUNS; ++i) {
        storage_t storage = {0};
        const esp_vision_libs_result_allocator_t allocator = {reserve, &storage};
        esp_vision_libs_bytes_buffer_t payload = {0};
        esp_vision_libs_qrcode_buffer_t qr = {0};
        esp_vision_libs_apriltag_buffer_t tag = {0};
        const esp_vision_libs_rectangles_config_t rect_cfg = {1000, SIZE_MAX};
        esp_vision_libs_rectangle_buffer_t rect = {0};
        esp_vision_libs_barcode_buffer_t bar = {0};
#ifdef OP_TRACE
        memset(op_us, 0, sizeof(op_us));
#endif
        const unsigned start = esp_timer_get_time();
        if (kind == 0) {
            CHECK(!esp_vision_libs_find_qrcodes_with_allocator(ctx, &src, &roi, &cfg, &allocator, &qr, &payload));
        } else if (kind == 1) {
            CHECK(!esp_vision_libs_find_apriltags_with_allocator(ctx, &src, &roi, &tags, &allocator, &tag));
        } else if (kind == 2) {
            CHECK(!esp_vision_libs_find_barcodes_with_allocator(ctx, &src, &roi, &cfg, &allocator, &bar, &payload));
        } else {
            CHECK(!esp_vision_libs_find_rectangles_with_allocator(ctx, &src, &roi, &rect_cfg, true, &allocator, &rect));
        }
        const unsigned elapsed = (unsigned)esp_timer_get_time() - start;
        const size_t count = qr.count + tag.count + bar.count + rect.count;
        CHECK(count == (size_t)positive * (kind == 3 ? 2 : 1) && esp_rom_crc32_le(0, mem, size) == crc);
        uint32_t checksum = crc;
        for (size_t j = 0; j < count; ++j) {
            CHECK(storage.calls == 1);
            if (kind == 1) {
                CHECK(tag.items[0].id == 0);
            } else if (kind != 3) {
                const char *expected = kind ? "4006381333931" : "ESP-VISION S2";
                CHECK(payload.size_bytes == strlen(expected) && !memcmp(payload.data, expected, payload.size_bytes));
            }
            const esp_vision_libs_rect_t b = kind == 0 ? qr.items[0].box : kind == 1 ? tag.items[0].box :
                                             kind == 2 ? bar.items[0].box : rect.items[j].box;
            const uint16_t bounds[] = {b.x, b.y, b.width, b.height};
            checksum = esp_rom_crc32_le(checksum, (const uint8_t *)bounds, sizeof(bounds));
        }
        printf("DETECT %d %d %d %u %08x\n", kind, positive, i, elapsed, (unsigned)checksum);
#ifdef OP_TRACE
        printf("DET_STAGE %d %d %d %u %u %u %u\n", kind, positive, i, op_us[0], op_us[1], op_us[2], storage.calls);
#endif
    }
    CHECK(!esp_vision_libs_context_destroy(&ctx));
}

static void geometry(uint8_t *mem)
{
    const float scales[] = {0.5f, 0.75f, 0.5f, 0.75f, 1.25f};
    for (int bpp = 1; bpp <= 2; ++bpp) {
        const int bytes = 128 * 64 * bpp;
        const esp_vision_libs_image_view_t src = {
            mem, bytes, 128, 64, 128 * bpp, bpp == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE
        };
        for (int k = 0; k < bytes; ++k) {
            mem[k] = k * 73 + k / 31;
        }
        for (int j = 0; j < 5; ++j) {
            const int w = 128 * scales[j], h = 64 * scales[j];
            const int size = w * h * bpp;
            esp_vision_libs_image_buffer_t dst = {mem + bytes, size, w, h, w * bpp, src.format};
            const esp_vision_libs_transform_config_t cfg = {
                .black_background = true, .x_scale = scales[j], .y_scale = scales[j], .rgb_channel = -1, .alpha = 255,
                .aspect = ESP_VISION_LIBS_ASPECT_EXPLICIT,
                .interpolation = j == 2 ? ESP_VISION_LIBS_AREA : j == 3 ? ESP_VISION_LIBS_BILINEAR : ESP_VISION_LIBS_NEAREST
            };
            for (int i = -1; i < RUNS; ++i) {
                memset(mem + bytes, 0xa5, size + 1);
                const unsigned start = esp_timer_get_time();
                CHECK(!esp_vision_libs_image_transform(NULL, &src, NULL, &cfg, &dst));
                const unsigned elapsed = (unsigned)esp_timer_get_time() - start;
                CHECK(mem[bytes + size] == 0xa5);
                printf("GEOM %d %d %d %u %08x\n", bpp, j, i, elapsed, (unsigned)esp_rom_crc32_le(0, mem + bytes, size));
            }
        }
    }
}

#if SOC_AHB_GDMA_SUPPORTED
static bool IRAM_ATTR completed(async_memcpy_handle_t handle, async_memcpy_event_t *event, void *argument)
{
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR(argument, &wake);
    return wake == pdTRUE;
}

static void transfers(void)
{
    const async_memcpy_config_t config = ASYNC_MEMCPY_DEFAULT_CONFIG();
    async_memcpy_handle_t handle;
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    uint8_t *data = heap_caps_aligned_alloc(32, 2 * 8192, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    CHECK(done && data);
    CHECK(esp_async_memcpy_install_gdma_ahb(&config, &handle) == ESP_OK);
    for (size_t size = 128; size <= 8192; size *= 8) {
        for (int i = -1; i < RUNS; ++i) {
            memset(data, i + 2, size);
            uint8_t *dst = data + 8192;
            memset(dst, 0, size);
            unsigned start = esp_timer_get_time();
            memcpy(dst, data, size);
            unsigned cpu = (unsigned)esp_timer_get_time() - start;
            CHECK(!memcmp(dst, data, size));
            memset(dst, 0, size);
            start = esp_timer_get_time();
            CHECK(esp_async_memcpy(handle, dst, data, size, completed, done) == ESP_OK);
            CHECK(xSemaphoreTake(done, pdMS_TO_TICKS(1000)) == pdTRUE);
            unsigned dma = (unsigned)esp_timer_get_time() - start;
            CHECK(!memcmp(dst, data, size));
            printf("TRANSFER %zu %d %u %u\n", size, i, cpu, dma);
        }
    }
    CHECK(esp_async_memcpy_uninstall(handle) == ESP_OK);
    vSemaphoreDelete(done);
    heap_caps_free(data);
}
#endif

static void colors(esp_vision_libs_context_t ctx, uint8_t *mem)
{
    for (int w = 319; w <= 320; ++w) {
        const int size = w * 24;
        for (int k = 0; k < size; ++k) {
            mem[k] = k * 73 + k / 31;
        }
        for (int j = 0; j < 4; ++j) {
            uint16_t palette[256];
            for (int k = 0; k < 512; ++k) {
                ((uint8_t *)palette)[k] = k * 11 + j;
            }
            const esp_vision_libs_colorize_config_t cfg = {palette, 256};
            const esp_vision_libs_image_view_t src = {
                mem, size, w, 24, w, j < 2 ? ESP_VISION_LIBS_BAYER_BGGR8 : ESP_VISION_LIBS_GRAY8
            };
            const int inset = j == 1;
            const esp_vision_libs_rect_t roi = {inset, inset, w - 2 * inset, 24 - 2 * inset};
            const int bytes = 2 * roi.width * roi.height;
            uint8_t *out = mem + 8192;
            esp_vision_libs_image_buffer_t dst = {
                out, bytes, roi.width, roi.height, 2 * roi.width, ESP_VISION_LIBS_RGB565_LE
            };
            for (int i = -1; i < RUNS; ++i) {
                memset(out, 0xa5, bytes + 1);
                const unsigned start = esp_timer_get_time();
                if (j < 2) {
                    CHECK(!esp_vision_libs_image_convert(ctx, &src, &roi, &dst));
                } else {
                    CHECK(!esp_vision_libs_image_colorize(ctx, &src, &roi, &cfg, &dst));
                }
                const unsigned elapsed = (unsigned)esp_timer_get_time() - start;
                CHECK(out[bytes] == 0xa5);
                if (j >= 2) {
                    for (int k = 0; k < size; ++k) {
                        CHECK(!memcmp(out + 2 * k, palette + mem[k], 2));
                    }
                    if (i == -1) {
                        esp_vision_libs_image_buffer_t odd = dst;
                        odd.data = out + bytes + 1;
                        out[2 * bytes + 1] = 0x5a;
                        CHECK(!esp_vision_libs_image_colorize(ctx, &src, &roi, &cfg, &odd));
                        CHECK(!memcmp(out, odd.data, bytes) && out[bytes] == 0xa5 && out[2 * bytes + 1] == 0x5a);
                    }
                }
                printf("COLOR %d %d %d %u %08x\n", w, j, i, elapsed, (unsigned)esp_rom_crc32_le(0, out, bytes));
            }
        }
    }
}

#if defined(OP_TRACE) && CONFIG_ESP_VISION_LIBS_TEMPLATE_PIE
static unsigned dot_calls;
uint32_t __real_evl_pie_template_dot_u8(const uint8_t *, const uint8_t *, size_t, size_t, uint32_t, uint32_t, uint32_t);
uint32_t __wrap_evl_pie_template_dot_u8(const uint8_t *row, const uint8_t *pattern, size_t stride,
                                        size_t pitch, uint32_t blocks, uint32_t h, uint32_t offset)
{
    ++dot_calls;
    return __real_evl_pie_template_dot_u8(row, pattern, stride, pitch, blocks, h, offset);
}
#endif

static void search(esp_vision_libs_context_t ctx, uint8_t *mem)
{
    uint8_t *pattern = mem + 2048;
    for (int w = 15; w <= 17; ++w) {
        for (int k = 0; k < w * 8; ++k) {
            pattern[k] = k * 73 + k / 7;
        }
        for (int j = 0; j < 4; ++j) {
            memset(mem, 0, 2048);
            for (int y = 0; y < 8; ++y) {
                uint8_t *row = mem + (y + 12) * 64;
                memcpy(row + (j == 2 ? 4 : 24), pattern + y * w, w);
                if (j == 2) {
                    memcpy(row + 36, pattern + y * w, w);
                }
            }
            const esp_vision_libs_image_view_t src = {mem, 2048, 64, 32, 64, ESP_VISION_LIBS_GRAY8};
            const esp_vision_libs_image_view_t needle = {pattern, w * 8, w, 8, w, ESP_VISION_LIBS_GRAY8};
            const esp_vision_libs_template_config_t cfg = {
                .method = j == 3 ? ESP_VISION_LIBS_SEARCH_DS : ESP_VISION_LIBS_SEARCH_EX,
                .threshold = -1, .step = j == 1 ? 2 : 1
            };
            for (int i = -1; i < RUNS; ++i) {
#if defined(OP_TRACE) && CONFIG_ESP_VISION_LIBS_TEMPLATE_PIE
                dot_calls = 0;
#endif
                esp_vision_libs_template_result_t result = {0};
                const unsigned start = esp_timer_get_time();
                CHECK(!esp_vision_libs_match_template(ctx, &src, &needle, NULL, &cfg, &result));
                const unsigned elapsed = (unsigned)esp_timer_get_time() - start;
#if defined(OP_TRACE) && CONFIG_ESP_VISION_LIBS_TEMPLATE_PIE
                printf("DOT %d %d %d %u\n", w, j, i, dot_calls);
                CHECK((dot_calls > 0) == (w == 16 && j != 3));
#endif
                const esp_vision_libs_rect_t b = result.box;
                CHECK(result.valid && b.width == w && b.height == 8);
                CHECK(b.x >= 0 && b.x + w <= 64 && b.y >= 0 && b.y + 8 <= 32);
                CHECK(j == 3 || (b.x == (j == 2 ? 4 : 24) && b.y == 12 && result.correlation > 0.99f));
                const uint8_t box[] = {b.x, b.y, b.width, b.height};
                printf("SEARCH %d %d %d %u %08x\n", w, j, i, elapsed, (unsigned)esp_rom_crc32_le(0, box, sizeof(box)));
            }
        }
    }
}

static void resources(const char *stage)
{
    const unsigned pools[] = {MALLOC_CAP_INTERNAL, MALLOC_CAP_SPIRAM};
    for (int i = 0; i < 2; ++i) {
        const unsigned caps = MALLOC_CAP_8BIT | pools[i];
        printf("RESOURCE %s %s %zu %zu %u\n", stage, i ? "psram" : "internal",
               heap_caps_get_free_size(caps), heap_caps_get_largest_free_block(caps),
               (unsigned)uxTaskGetStackHighWaterMark(NULL));
    }
}

static void repeat_conversion(void)
{
    enum { WIDTH = 320, HEIGHT = 48, BYTES = WIDTH * HEIGHT * 2 };
    const uint8_t yuv[] = {76, 85, 76, 255, 29, 255, 29, 107};
    const uint8_t rgb[] = {0, 248, 0, 248, 31, 0, 31, 0};
    resources("start");
    const esp_vision_libs_context_config_t limits = {
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t ctx = NULL;
    CHECK(!esp_vision_libs_context_create(&limits, &ctx));
    uint8_t *mem = heap_caps_aligned_alloc(128, 2 * BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    CHECK(mem);
    const esp_vision_libs_image_view_t src = {mem, BYTES, WIDTH, HEIGHT, 2 * WIDTH, ESP_VISION_LIBS_YUYV422};
    esp_vision_libs_image_buffer_t dst = {mem + BYTES, BYTES, WIDTH, HEIGHT, 2 * WIDTH, ESP_VISION_LIBS_RGB565_LE};
    for (int k = 0; k < BYTES; k += 8) {
        memcpy(mem + k, yuv, 8);
        memcpy(mem + BYTES + k, rgb, 8);
    }
    uint32_t expected = esp_rom_crc32_le(0, mem + BYTES, BYTES);
    for (int i = 0; i <= OP_LOOPS; ++i) {
        memset(mem + BYTES, 0, BYTES);
        CHECK(!esp_vision_libs_image_convert(ctx, &src, NULL, &dst));
        CHECK(esp_rom_crc32_le(0, mem + BYTES, BYTES) == expected);
        if (!i) {
            resources("warm");
        }
        if (!(i % 32)) {
            vTaskDelay(1);
        }
    }
    resources("end");
    esp_vision_libs_memory_info_t info;
    CHECK(!esp_vision_libs_context_get_memory_info(ctx, &info));
    printf("REPEATED %d %08x %zu %zu\n", OP_LOOPS, (unsigned)expected,
           info.workspace_internal_high_water, info.workspace_psram_high_water);
    heap_caps_free(mem);
    CHECK(!esp_vision_libs_context_destroy(&ctx));
    resources("released");
}

static void queries(uint8_t *mem)
{
    const esp_vision_libs_image_buffer_t buf = {mem, 4096, 64, 64, 64, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t src = {mem, 4096, 64, 64, 64, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_image_view_t rgb = {mem, 8192, 64, 64, 128, ESP_VISION_LIBS_RGB565_LE};
    const esp_vision_libs_image_view_t needle = {mem + 4096, 256, 16, 16, 16, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_template_config_t cfg = {ESP_VISION_LIBS_SEARCH_EX, 0.95f, 2};
    const size_t expected[] = {0, 12 * 64 + 15, 4 * 64, 8 * 64 + 3};
    const char *names[] = {"image_buffer_as_view", "image_canny_workspace", "image_rgb565_mean3_workspace",
                           "match_template_workspace"
                          };
    enum { COUNT = 100 };
    struct {
        unsigned cycles, ticks;
    } samples[COUNT];
    for (int op = 0; op < 4; ++op) {
        for (unsigned batch = 16; batch <= 256; batch *= 4) {
            for (int i = -3; i < COUNT; ++i) {
                esp_vision_libs_image_view_t view = {0};
                size_t bytes = 0;
                unsigned status = 0;
                const int core = xPortGetCoreID();
                const TickType_t tick = xTaskGetTickCount();
                const uint32_t start = esp_cpu_get_cycle_count();
                for (unsigned j = 0; j < batch; ++j) {
                    switch (op) {
                    case 0:
                        status |= esp_vision_libs_image_buffer_as_view(&buf, 4096, &view);
                        break;
                    case 1:
                        status |= esp_vision_libs_image_canny_workspace(&src, NULL, &bytes);
                        break;
                    case 2:
                        status |= esp_vision_libs_image_rgb565_mean3_workspace(&rgb, &bytes);
                        break;
                    default:
                        status |= esp_vision_libs_match_template_workspace(&src, &needle, NULL, &cfg, &bytes);
                    }
                }
                const uint32_t cycles = esp_cpu_get_cycle_count() - start;
                const TickType_t ticks = xTaskGetTickCount() - tick;
                CHECK(core == xPortGetCoreID() && cycles && !status && bytes == expected[op]);
                CHECK(op || (view.data == mem && view.size_bytes == 4096 && view.width == 64 && view.height == 64 &&
                             view.stride_bytes == 64 && view.format == ESP_VISION_LIBS_GRAY8));
                if (i >= 0) {
                    samples[i].cycles = cycles;
                    samples[i].ticks = ticks;
                }
            }
            for (int i = 0; i < COUNT; ++i) {
                printf("QUERY %s %u %d %u %u\n", names[op], batch, i, samples[i].cycles, samples[i].ticks);
            }
            vTaskDelay(1);
        }
    }
}

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(1500));
    const esp_vision_libs_context_config_t cfg = {
        .workspace_psram_bytes = 2 * 1024 * 1024, .persistent_internal_limit = SIZE_MAX,
        .persistent_psram_limit = SIZE_MAX, .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
    };
    esp_vision_libs_context_t ctx = NULL;
    CHECK(!esp_vision_libs_context_create(&cfg, &ctx));
    uint8_t *mem = heap_caps_aligned_alloc(128, 3 * N, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    CHECK(mem);
    filters(ctx, mem);
    drawing(ctx, mem);
    search(ctx, mem);
    colors(ctx, mem);
    CHECK(!esp_vision_libs_context_destroy(&ctx));
    for (int k = 0; k < 4; ++k) {
        detection(mem, k, 0);
        detection(mem, k, 1);
    }
    geometry(mem);
    queries(mem);
#if SOC_AHB_GDMA_SUPPORTED
    transfers();
#endif
    heap_caps_free(mem);
    repeat_conversion();
    puts("OP_PASS");
}
