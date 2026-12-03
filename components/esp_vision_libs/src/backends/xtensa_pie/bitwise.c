/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_backend.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern evl_pointwise_blocks_fn evl_s3_pie_and;
extern evl_pointwise_blocks_fn evl_s3_pie_nand;
extern evl_pointwise_blocks_fn evl_s3_pie_or;
extern evl_pointwise_blocks_fn evl_s3_pie_nor;
extern evl_pointwise_blocks_fn evl_s3_pie_xor;
extern evl_pointwise_blocks_fn evl_s3_pie_xnor;

bool evl_xtensa_pie_task_allowed(void)
{
    if (xPortInIsrContext() || !xPortCanYield()) {
        return false;
    }
#if configNUM_CORES > 1
    // The first CP3 instruction would pin a migratable task.
#if CONFIG_FREERTOS_SMP
#if configUSE_CORE_AFFINITY
    const UBaseType_t affinity = vTaskCoreAffinityGet(NULL);
    if (affinity != 1U && affinity != 2U) {
        return false;
    }
#else
    return false;
#endif
#else
    if (xTaskGetCoreID(NULL) == tskNO_AFFINITY) {
        return false;
    }
#endif
#endif
    return true;
}

bool evl_xtensa_pie_bitwise(math_op_t op, const esp_vision_libs_image_view_t *source,
                            const esp_vision_libs_image_view_t *other,
                            esp_vision_libs_image_buffer_t *destination)
{
    if (op > MATH_XNOR || !evl_xtensa_pie_task_allowed()) {
        return false;
    }
    static evl_pointwise_blocks_fn *const rows[] = {
        [MATH_AND] = evl_s3_pie_and,
        [MATH_NAND] = evl_s3_pie_nand,
        [MATH_OR] = evl_s3_pie_or,
        [MATH_NOR] = evl_s3_pie_nor,
        [MATH_XOR] = evl_s3_pie_xor,
        [MATH_XNOR] = evl_s3_pie_xnor,
    };
    return evl_image_pointwise_aligned(op, source, other, destination, rows[op]);
}
