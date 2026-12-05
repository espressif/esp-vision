/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "png_decode.h"
#include "evl_resource.h"
#include "host_port.h"
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
    esp_vision_libs_context_t context;
    esp_vision_libs_bytes_view_t input;
    uint8_t pixels[13 * 11 * 2];
} worker_t;
static atomic_int ready;
static atomic_bool go;
static void *run(void *opaque)
{
    worker_t *worker = opaque;
    atomic_fetch_add(&ready, 1);
    while (!atomic_load(&go)) {
        sched_yield();
    }
    esp_vision_libs_image_buffer_t out = {worker->pixels, sizeof(worker->pixels), 13, 11, 26, ESP_VISION_LIBS_RGB565_LE};
    for (int i = 0; i < 10; ++i) {
        assert(evl_context_enter(worker->context) == ESP_VISION_LIBS_OK);
        assert(evl_png_decode_locked(worker->context, worker->input, &out, (esp_vision_libs_color_t) {
            17, 83, 211
        }) == ESP_VISION_LIBS_OK);
        evl_context_leave(worker->context);
    }
    return NULL;
}
int main(int argc, char **argv)
{
    if (argc != 2) {
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f || fseek(f, 0, SEEK_END)) {
        return 3;
    }
    long size = ftell(f);
    if (size <= 0 || fseek(f, 0, SEEK_SET)) {
        return 4;
    }
    uint8_t *data = malloc((size_t)size);
    if (!data || fread(data, 1, (size_t)size, f) != (size_t)size || fclose(f)) {
        return 5;
    }
    esp_vision_libs_context_config_t config = {0};
    config.persistent_internal_limit = config.total_peak_internal_limit = 1024 * 1024;
    config.persistent_psram_limit = config.total_peak_psram_limit = 1024 * 1024;
    worker_t workers[2] = {0};
    pthread_t threads[2];
    for (int i = 0; i < 2; ++i) {
        workers[i].input = (esp_vision_libs_bytes_view_t) {
            data, (size_t)size
        };
        assert(esp_vision_libs_context_create(&config, &workers[i].context) == ESP_VISION_LIBS_OK);
        assert(!pthread_create(&threads[i], NULL, run, &workers[i]));
    }
    while (atomic_load(&ready) != 2) {
        sched_yield();
    }
    atomic_store(&go, true);
    for (int i = 0; i < 2; ++i) {
        assert(!pthread_join(threads[i], NULL));
    }
    assert(!memcmp(workers[0].pixels, workers[1].pixels, sizeof(workers[0].pixels)));
    for (int i = 0; i < 2; ++i) {
        assert(esp_vision_libs_context_destroy(&workers[i].context) == ESP_VISION_LIBS_OK);
    }
    assert(!test_port_blocks());
    fwrite(workers[0].pixels, 1, sizeof(workers[0].pixels), stdout);
    free(data);
    return 0;
}
