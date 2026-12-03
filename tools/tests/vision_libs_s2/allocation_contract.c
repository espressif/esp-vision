/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_contract.h"
#include "esp_vision_libs/image/transform.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/math.h"
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/statistics.h"
#include "esp_vision_libs/task/blob.h"
#include "esp_vision_libs/task/geometry.h"
#include "esp_vision_libs/task/tag.h"
#include "esp_vision_libs/task/template.h"
#include "esp_vision_libs/task/barcode.h"
#include "host_port.h"
#include <stdio.h>
#include <string.h>
#define CHECK(c) do { if (!(c)) { printf("S2_ALLOC_FAIL %s:%d %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
#define OK(c) do { esp_vision_libs_status_t check_status = (c); if (check_status != ESP_VISION_LIBS_OK) { printf("S2_STATUS %s:%d status=%d\n", __FILE__, __LINE__, (int)check_status); } CHECK(check_status == ESP_VISION_LIBS_OK); } while (0)

int vision_libs_s2_allocation_contract(void)
{
    test_port_reset();
    esp_vision_libs_context_config_t limits = {0};
    limits.workspace_internal_bytes = 65536;
    limits.persistent_internal_limit = 131072;
    limits.total_peak_internal_limit = 262144;
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&limits, &context));
    uint8_t pixels[64] = {0};
    pixels[18] = pixels[19] = pixels[26] = pixels[27] = 255;
    const esp_vision_libs_image_view_t image = {pixels, sizeof(pixels), 8, 8, 8, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_threshold_t threshold = {{200, 0, 0}, {255, 0, 0}};
    esp_vision_libs_blobs_config_t config = {0};
    config.thresholds = (esp_vision_libs_thresholds_t) {
        &threshold, 1, false
    };
    config.x_stride = config.y_stride = 1;
    config.x_hist_bins_max = config.y_hist_bins_max = 8;
    config.max_results = 4;
    esp_vision_libs_blob_t items[4];
    uint32_t bins[64];
    esp_vision_libs_blob_buffer_t result = {items, 4, 0, 0};
    esp_vision_libs_u32_buffer_t histograms = {bins, 64, 0, 0};
    const size_t before_calls = test_port_calls();
    const size_t blocks = test_port_blocks(), internal = test_port_live(EVL_POOL_INTERNAL), psram = test_port_live(EVL_POOL_PSRAM);
    OK(esp_vision_libs_find_blobs(context, &image, NULL, &config, NULL, &result, &histograms));
    const size_t allocation_count = test_port_calls() - before_calls;
    CHECK(allocation_count > 0 && result.count == 1);
    CHECK(test_port_blocks() == blocks && test_port_live(EVL_POOL_INTERNAL) == internal && test_port_live(EVL_POOL_PSRAM) == psram);
    for (size_t fail = 1; fail <= allocation_count; ++fail) {
        test_port_fail_at(test_port_calls() + fail);
        const esp_vision_libs_status_t status = esp_vision_libs_find_blobs(context, &image, NULL, &config, NULL, &result, &histograms);
        CHECK(status == ESP_VISION_LIBS_NO_MEMORY && result.count == 0 && histograms.count == 0);
        test_port_fail_at(0);
        CHECK(test_port_blocks() == blocks && test_port_live(EVL_POOL_INTERNAL) == internal && test_port_live(EVL_POOL_PSRAM) == psram);
        esp_vision_libs_memory_info_t memory = {0};
        OK(esp_vision_libs_context_get_memory_info(context, &memory));
        OK(esp_vision_libs_find_blobs(context, &image, NULL, &config, NULL, &result, &histograms));
        CHECK(result.count == 1 && items[0].pixels == 4);
    }
    OK(esp_vision_libs_context_destroy(&context));
    CHECK(test_port_blocks() == 0);
    printf("VISION_LIBS_S2_ALLOCATION_PASS points=%zu\n", allocation_count);
    return 0;
}
