/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_async_memcpy.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { \
        printf("S3_GDMA_COPY_FAIL line=%d %s\n", __LINE__, #condition); abort(); \
    } } while (0)

enum { CACHE_BLOCK = 64, DMA_SAMPLES = 32 };

static bool copy_complete(async_memcpy_handle_t handle, async_memcpy_event_t *event, void *argument)
{
    (void)handle;
    (void)event;
    BaseType_t awakened = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)argument, &awakened);
    return awakened == pdTRUE;
}

static int cycle_order(const void *a, const void *b)
{
    const uint32_t left = *(const uint32_t *)a, right = *(const uint32_t *)b;
    return (left > right) - (left < right);
}

static void compare_copy(const char *domain, uint32_t capabilities, size_t bytes)
{
    uint8_t *a = heap_caps_aligned_alloc(CACHE_BLOCK, bytes + 2 * CACHE_BLOCK, capabilities | MALLOC_CAP_8BIT);
    uint8_t *b = heap_caps_aligned_alloc(CACHE_BLOCK, bytes + 2 * CACHE_BLOCK, capabilities | MALLOC_CAP_8BIT);
    CHECK(a && b);
    uint8_t *source = a + CACHE_BLOCK;
    uint8_t *destination = b + CACHE_BLOCK;
    for (size_t i = 0; i < bytes; ++i) {
        source[i] = (uint8_t)((i * 137) ^ (i >> 5) ^ (i >> 13));
    }
    memset(b, 0x5a, CACHE_BLOCK);
    memset(destination + bytes, 0x5a, CACHE_BLOCK);
    const size_t free_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const size_t low_before = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const async_memcpy_config_t config = {.backlog = 1, .dma_burst_size = CACHE_BLOCK};
    async_memcpy_handle_t handle;
    CHECK(esp_async_memcpy_install_gdma_ahb(&config, &handle) == ESP_OK);
    StaticSemaphore_t semaphore_storage;
    SemaphoreHandle_t completed = xSemaphoreCreateBinaryStatic(&semaphore_storage);
    CHECK(completed);
    const size_t free_with_driver = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint32_t cycles[2][DMA_SAMPLES];
    for (unsigned sample = 0; sample < DMA_SAMPLES + 4; ++sample) {
        for (unsigned phase = 0; phase < 2; ++phase) {
            const bool dma = (sample + phase) % 2;
            source[0] = sample + 1;
            source[bytes - 1] = sample + 17;
            // Dirty destination cache lines before transferring into the same addresses.
            memset(destination, 0xcc, bytes);
            const uint32_t start = esp_cpu_get_cycle_count();
            if (dma) {
                CHECK(esp_async_memcpy(handle, destination, source, bytes, copy_complete, completed) == ESP_OK);
                // On timeout, abort the dedicated fixture while the driver still owns the buffers.
                CHECK(xSemaphoreTake(completed, pdMS_TO_TICKS(1000)) == pdTRUE);
            } else {
                memcpy(destination, source, bytes);
            }
            const uint32_t elapsed = esp_cpu_get_cycle_count() - start;
            CHECK(memcmp(destination, source, bytes) == 0);
            for (size_t i = 0; i < CACHE_BLOCK; ++i) {
                CHECK(b[i] == 0x5a && destination[bytes + i] == 0x5a);
            }
            if (sample >= 4) {
                cycles[dma][sample - 4] = elapsed;
            }
        }
    }
    CHECK(esp_async_memcpy_uninstall(handle) == ESP_OK);
    const size_t free_after = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const size_t low_after = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    for (unsigned backend = 0; backend < 2; ++backend) {
        qsort(cycles[backend], DMA_SAMPLES, sizeof(cycles[backend][0]), cycle_order);
        printf("S3_GDMA_COPY domain=%s backend=%s bytes=%zu n=%d p50_cycles=%lu p95_cycles=%lu "
               "internal_free_before=%zu internal_free_with_driver=%zu internal_free_after=%zu "
               "internal_low_before=%zu internal_low_after=%zu\n",
               domain, backend ? "ahb_gdma" : "memcpy", bytes, DMA_SAMPLES,
               (unsigned long)cycles[backend][DMA_SAMPLES / 2 - 1],
               (unsigned long)cycles[backend][(DMA_SAMPLES * 95 + 99) / 100 - 1],
               free_before, free_with_driver, free_after, low_before, low_after);
    }
    free(a);
    free(b);
}

void s3_dma_copy_test(void)
{
    // Install the ISR on the calling task's core so its queue updates finish before the wait returns.
    CHECK(xTaskGetCoreID(NULL) == xPortGetCoreID());
    compare_copy("sram", MALLOC_CAP_INTERNAL, 16 * 1024);
#if CONFIG_SPIRAM
    compare_copy("psram", MALLOC_CAP_SPIRAM, 320 * 240);
    compare_copy("psram", MALLOC_CAP_SPIRAM, 320 * 240 * 2);
#else
    puts("S3_GDMA_COPY_PSRAM not_configured");
#endif
}
