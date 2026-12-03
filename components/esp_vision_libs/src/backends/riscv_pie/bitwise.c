/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern evl_pointwise_blocks_fn evl_pie_and;
extern evl_pointwise_blocks_fn evl_pie_nand;
extern evl_pointwise_blocks_fn evl_pie_or;
extern evl_pointwise_blocks_fn evl_pie_nor;
extern evl_pointwise_blocks_fn evl_pie_xor;
extern evl_pointwise_blocks_fn evl_pie_xnor;
extern evl_pointwise_blocks_fn evl_pie_gray_add;
extern evl_pointwise_blocks_fn evl_pie_gray_sub;
extern evl_pointwise_blocks_fn evl_pie_gray_rsub;
extern evl_pointwise_blocks_fn evl_pie_gray_min;
extern evl_pointwise_blocks_fn evl_pie_gray_max;
extern evl_pointwise_blocks_fn evl_pie_gray_difference;

#if defined(ESP_VISION_LIBS_RISCV_PIE_RGB565)
extern evl_pointwise_blocks_fn evl_pie_rgb565_add;
extern evl_pointwise_blocks_fn evl_pie_rgb565_sub;
extern evl_pointwise_blocks_fn evl_pie_rgb565_rsub;
extern evl_pointwise_blocks_fn evl_pie_rgb565_min;
extern evl_pointwise_blocks_fn evl_pie_rgb565_max;
extern evl_pointwise_blocks_fn evl_pie_rgb565_difference;
#endif

bool evl_pie_task_allowed(void)
{
    if (xPortInIsrContext() || !xPortCanYield()) {
        return false;
    }
#if CONFIG_IDF_TARGET_ESP32S31
    // S31 only has PIE on core 1. Preserve the caller's affinity.
    if (xTaskGetCoreID(NULL) != 1) {
        return false;
    }
#elif configNUM_CORES > 1
    // FreeRTOS would pin a migratable task on its first PIE instruction.
    if (xTaskGetCoreID(NULL) == tskNO_AFFINITY) {
        return false;
    }
#endif
    return true;
}

bool evl_pie_pointwise(math_op_t op, const esp_vision_libs_image_view_t *source,
                       const esp_vision_libs_image_view_t *other,
                       esp_vision_libs_image_buffer_t *destination)
{
    if (op >= MATH_DRAW) {
        return false;
    }
    if (op > MATH_XNOR && source->format != ESP_VISION_LIBS_GRAY8) {
#if defined(ESP_VISION_LIBS_RISCV_PIE_RGB565)
        if (source->format == ESP_VISION_LIBS_RGB565_LE && evl_pie_task_allowed()) {
            static evl_pointwise_blocks_fn *const rgb565_rows[] = {
                [MATH_ADD - MATH_ADD] = evl_pie_rgb565_add,
                [MATH_SUB - MATH_ADD] = evl_pie_rgb565_sub,
                [MATH_RSUB - MATH_ADD] = evl_pie_rgb565_rsub,
                [MATH_MIN - MATH_ADD] = evl_pie_rgb565_min,
                [MATH_MAX - MATH_ADD] = evl_pie_rgb565_max,
                [MATH_DIFFERENCE - MATH_ADD] = evl_pie_rgb565_difference,
            };
            return evl_image_pointwise_aligned(op, source, other, destination, rgb565_rows[op - MATH_ADD]);
        }
#endif
        return false;
    }
    if (!evl_pie_task_allowed()) {
        return false;
    }
    static evl_pointwise_blocks_fn *const rows[] = {
        [MATH_AND] = evl_pie_and,
        [MATH_NAND] = evl_pie_nand,
        [MATH_OR] = evl_pie_or,
        [MATH_NOR] = evl_pie_nor,
        [MATH_XOR] = evl_pie_xor,
        [MATH_XNOR] = evl_pie_xnor,
        [MATH_ADD] = evl_pie_gray_add,
        [MATH_SUB] = evl_pie_gray_sub,
        [MATH_RSUB] = evl_pie_gray_rsub,
        [MATH_MIN] = evl_pie_gray_min,
        [MATH_MAX] = evl_pie_gray_max,
        [MATH_DIFFERENCE] = evl_pie_gray_difference,
    };
    return evl_image_pointwise_aligned(op, source, other, destination, rows[op]);
}
