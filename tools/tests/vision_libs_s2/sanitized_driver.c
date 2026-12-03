/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_contract.h"
#include <stdio.h>
int main(void)
{
    int (*const groups[])(void) = {
        vision_libs_s2_native_runtime_contract, vision_libs_s2_pixel_contract, vision_libs_s2_image_contract,
        vision_libs_s2_filter_contract, vision_libs_s2_statistics_contract,
        vision_libs_s2_threshold_count_contract, vision_libs_s2_threshold_pack_contract,
        vision_libs_s2_math_contract, vision_libs_s2_draw_contract,
        vision_libs_s2_rgb888_draw_contract, vision_libs_s2_workspace_contract,
        vision_libs_s2_features_contract, vision_libs_s2_allocation_contract,
        vision_libs_s2_geometry_contract, vision_libs_s2_qr_contract,
        vision_libs_s2_detector_geometry_contract, vision_libs_s2_apriltag_contract,
        vision_libs_s2_codec_contract, vision_libs_s2_codec_extended_contract
    };
    for (size_t i = 0; i < sizeof(groups) / sizeof(groups[0]); ++i) {
        if (groups[i]()) {
            return 1;
        }
    }
    puts("VISION_LIBS_S2_SANITIZERS_PASS");
    return 0;
}
