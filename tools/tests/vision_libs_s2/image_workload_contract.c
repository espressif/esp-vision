/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_workload_contract.h"
#include "esp_vision_libs/image/transform.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/math.h"
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/statistics.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#define WORKLOAD_WIDTH 320U
#define WORKLOAD_HEIGHT 240U
#define WORKLOAD_REPEATS 10U
#define WORKLOAD_BYTES ((size_t)WORKLOAD_WIDTH * WORKLOAD_HEIGHT * 3U)

static uint8_t workload_pixel(size_t byte)
{
    return (uint8_t)(byte * 37U + (byte >> 9) + 11U);
}

static bool workload_memory_matches(const esp_vision_libs_memory_info_t *current,
                                    const esp_vision_libs_memory_info_t *baseline,
                                    const esp_vision_libs_context_config_t *limits)
{
    return current->accounting_complete &&
           current->owned_internal_current == baseline->owned_internal_current &&
           current->owned_psram_current == baseline->owned_psram_current &&
           current->workspace_internal_reserved == baseline->workspace_internal_reserved &&
           current->workspace_psram_reserved == baseline->workspace_psram_reserved &&
           current->model_arena_bytes == baseline->model_arena_bytes &&
           current->borrowed_asset_bytes == baseline->borrowed_asset_bytes &&
           current->owned_internal_peak <= limits->total_peak_internal_limit &&
           current->owned_psram_peak <= limits->total_peak_psram_limit &&
           current->workspace_internal_high_water <= limits->workspace_internal_bytes &&
           current->workspace_psram_high_water <= limits->workspace_psram_bytes;
}

int vision_libs_s2_image_workload_contract(void)
{
    int failed = 1;
    esp_vision_libs_context_t context = NULL;
    uint8_t *source_bytes = heap_caps_malloc(WORKLOAD_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *output_bytes = heap_caps_malloc(WORKLOAD_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    const esp_vision_libs_context_config_t limits = {
        .workspace_internal_bytes = 4U * 1024U,
        .workspace_psram_bytes = 1024U * 1024U,
        .persistent_internal_limit = 32U * 1024U,
        .persistent_psram_limit = 2U * 1024U * 1024U,
        .total_peak_internal_limit = 64U * 1024U,
        .total_peak_psram_limit = 2U * 1024U * 1024U,
        .allow_psram_fallback_to_internal = false,
    };
    if (!source_bytes || !output_bytes) {
        printf("S2_IMAGE_WORKLOAD_FAIL caller_psram_allocation bytes=%zu\n", 2U * WORKLOAD_BYTES);
        goto cleanup;
    }
    esp_vision_libs_status_t status = esp_vision_libs_context_create(&limits, &context);
    if (status != ESP_VISION_LIBS_OK) {
        printf("S2_IMAGE_WORKLOAD_FAIL context_create status=%d\n", (int)status);
        goto cleanup;
    }
    esp_vision_libs_memory_info_t baseline = {0}, current = {0};
    status = esp_vision_libs_context_get_memory_info(context, &baseline);
    if (status != ESP_VISION_LIBS_OK || !workload_memory_matches(&baseline, &baseline, &limits) ||
            baseline.workspace_internal_reserved != limits.workspace_internal_bytes ||
            baseline.workspace_psram_reserved != limits.workspace_psram_bytes) {
        printf("S2_IMAGE_WORKLOAD_FAIL baseline status=%d\n", (int)status);
        goto cleanup;
    }
    for (size_t i = 0; i < WORKLOAD_BYTES; ++i) {
        source_bytes[i] = workload_pixel(i);
    }
    const esp_vision_libs_image_view_t source = {
        source_bytes, WORKLOAD_BYTES, WORKLOAD_WIDTH, WORKLOAD_HEIGHT,
        WORKLOAD_WIDTH * 3U, ESP_VISION_LIBS_RGB888
    };
    esp_vision_libs_image_buffer_t output = {
        output_bytes, WORKLOAD_BYTES, WORKLOAD_WIDTH, WORKLOAD_HEIGHT,
        WORKLOAD_WIDTH * 3U, ESP_VISION_LIBS_RGB888
    };
    const esp_vision_libs_operand_t operand = {
        .kind = ESP_VISION_LIBS_OPERAND_IMAGE,
        .image = &source,
    };
    /* An opaque palette exercises the RGB888 shared-alpha renderer while the
     * exact expected result remains an independently checkable identity. */
    uint8_t alpha_palette[256];
    memset(alpha_palette, 255, sizeof(alpha_palette));
    const esp_vision_libs_transform_config_t transform = {
        .x_scale = 1, .y_scale = 1,
        .interpolation = ESP_VISION_LIBS_NEAREST,
        .black_background = true,
        .aspect = ESP_VISION_LIBS_ASPECT_EXPLICIT,
        .rgb_channel = -1, .alpha = 255,
        .alpha_palette = alpha_palette,
        .alpha_palette_count = sizeof(alpha_palette),
    };
    printf("S2_IMAGE_WORKLOAD_CONFIG width=%u height=%u format=RGB888 repeats=%u opaque_alpha_palette=1 caller_psram_bytes=%zu workspace_internal=%zu workspace_psram=%zu peak_internal_limit=%zu peak_psram_limit=%zu fallback=0\n",
           WORKLOAD_WIDTH, WORKLOAD_HEIGHT, WORKLOAD_REPEATS, 2U * WORKLOAD_BYTES,
           limits.workspace_internal_bytes, limits.workspace_psram_bytes,
           limits.total_peak_internal_limit, limits.total_peak_psram_limit);
    for (unsigned operation = 0; operation < 2; ++operation) {
        const char *name = operation ? "draw_image" : "image_transform";
        uint64_t minimum = UINT64_MAX, maximum = 0, total = 0;
        for (unsigned iteration = 0; iteration < WORKLOAD_REPEATS; ++iteration) {
            memset(output_bytes, 0xa5, WORKLOAD_BYTES);
            const int64_t start = esp_timer_get_time();
            if (operation) {
                status = esp_vision_libs_draw_image(context, &output, &operand,
                (esp_vision_libs_point_t) {
                    0, 0
                }, NULL, &transform);
            } else {
                status = esp_vision_libs_image_transform(context, &source, NULL, &transform, &output);
            }
            const int64_t elapsed = esp_timer_get_time() - start;
            if (status != ESP_VISION_LIBS_OK || elapsed < 0) {
                printf("S2_IMAGE_WORKLOAD_FAIL op=%s iteration=%u status=%d elapsed_us=%" PRId64 "\n",
                       name, iteration, (int)status, elapsed);
                goto cleanup;
            }
            for (size_t i = 0; i < WORKLOAD_BYTES; ++i) {
                uint8_t expected = workload_pixel(i);
                if (source_bytes[i] != expected || output_bytes[i] != expected) {
                    printf("S2_IMAGE_WORKLOAD_FAIL op=%s iteration=%u byte=%zu expected=%u source=%u output=%u\n",
                           name, iteration, i, expected, source_bytes[i], output_bytes[i]);
                    goto cleanup;
                }
            }
            status = esp_vision_libs_context_get_memory_info(context, &current);
            if (status != ESP_VISION_LIBS_OK || !workload_memory_matches(&current, &baseline, &limits)) {
                printf("S2_IMAGE_WORKLOAD_FAIL op=%s iteration=%u memory_status=%d owned_internal=%zu baseline_internal=%zu owned_psram=%zu baseline_psram=%zu\n",
                       name, iteration, (int)status, current.owned_internal_current,
                       baseline.owned_internal_current, current.owned_psram_current, baseline.owned_psram_current);
                goto cleanup;
            }
            uint64_t duration = (uint64_t)elapsed;
            minimum = duration < minimum ? duration : minimum;
            maximum = duration > maximum ? duration : maximum;
            total += duration;
            /* Scheduler delay, verification and memory queries are outside the
             * measured API interval. No watchdog configuration is changed. */
            vTaskDelay(1);
        }
        printf("S2_IMAGE_WORKLOAD op=%s repeats=%u min_us=%" PRIu64 " max_us=%" PRIu64 " avg_us=%" PRIu64 " owned_internal=%zu owned_psram=%zu workspace_internal_high_water=%zu workspace_psram_high_water=%zu\n",
               name, WORKLOAD_REPEATS, minimum, maximum, total / WORKLOAD_REPEATS,
               current.owned_internal_current, current.owned_psram_current,
               current.workspace_internal_high_water, current.workspace_psram_high_water);
    }
    failed = 0;
cleanup:
    if (context) {
        esp_vision_libs_status_t destroy_status = esp_vision_libs_context_destroy(&context);
        if (destroy_status != ESP_VISION_LIBS_OK) {
            printf("S2_IMAGE_WORKLOAD_FAIL context_destroy status=%d\n", (int)destroy_status);
            failed = 1;
        }
    }
    heap_caps_free(output_bytes);
    heap_caps_free(source_bytes);
    if (!failed) {
        printf("S2_IMAGE_WORKLOAD_PASS\n");
    }
    return failed;
}
