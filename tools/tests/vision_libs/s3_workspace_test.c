/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_resource.h"
#include "host_port.h"
#include <assert.h>
#include <stdint.h>
#include <string.h>

enum { ROWS = 3, WIDTH = 160, BYTES = WIDTH * ROWS };

static size_t exercise(evl_pool_t pool, bool lazy, size_t limit, bool success)
{
    test_port_reset();
    esp_vision_libs_context_config_t config = {
        .persistent_internal_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX,
        .persistent_psram_limit = limit,
        .total_peak_psram_limit = limit,
    };
    if (!lazy) {
        if (pool == EVL_POOL_INTERNAL) {
            config.workspace_internal_bytes = BYTES;
        } else {
            config.workspace_psram_bytes = BYTES;
        }
    }
    esp_vision_libs_context_t context = NULL;
    esp_vision_libs_status_t status = esp_vision_libs_context_create(&config, &context);
    if (!success && !lazy) {
        assert(status == ESP_VISION_LIBS_NO_MEMORY && !context && !test_port_blocks());
        return 0;
    }
    assert(status == ESP_VISION_LIBS_OK);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    if (lazy) {
        assert(evl_workspace_reserve_empty(context, pool, SIZE_MAX) == ESP_VISION_LIBS_INVALID_ARGUMENT);
        status = evl_workspace_reserve_empty(context, pool, BYTES);
    }
    if (success) {
        assert(status == ESP_VISION_LIBS_OK);
        assert(evl_workspace_available(context, pool, 16) == BYTES);
        void *data = NULL;
        assert(evl_workspace_alloc(context, pool, BYTES, 1, &data) == ESP_VISION_LIBS_OK);
        assert(((uintptr_t)data & 15) == 0);
        memset(data, 0x5a, BYTES);
        assert(evl_workspace_available(context, pool, 1) == 0);
    } else {
        assert(status == ESP_VISION_LIBS_NO_MEMORY && !evl_workspace_reserved(context, pool));
    }
    evl_context_leave(context);
    const size_t charge = test_port_live(pool);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK);
    assert(!test_port_blocks());
    return charge;
}

int main(void)
{
    const size_t charge = exercise(EVL_POOL_PSRAM, false, SIZE_MAX, true);
    assert(charge > BYTES);
    for (int lazy = 0; lazy <= 1; ++lazy) {
        exercise(EVL_POOL_INTERNAL, lazy, SIZE_MAX, true);
        assert(exercise(EVL_POOL_PSRAM, lazy, charge, true) == charge);
        exercise(EVL_POOL_PSRAM, lazy, charge - 1, false);
    }
    return 0;
}
