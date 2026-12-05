/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef VISION_LIBS_S2_IMAGE_CONTRACT_H
#define VISION_LIBS_S2_IMAGE_CONTRACT_H
#ifdef __cplusplus
extern "C" {
#endif
int vision_libs_s2_native_runtime_contract(void);
int vision_libs_s2_pixel_contract(void);
int vision_libs_s2_image_contract(void);
int vision_libs_s2_filter_contract(void);
int vision_libs_s2_threshold_pack_contract(void);
int vision_libs_s2_statistics_contract(void);
int vision_libs_s2_threshold_count_contract(void);
int vision_libs_s2_features_contract(void);
int vision_libs_s2_codec_contract(void);
int vision_libs_s2_codec_extended_contract(void);
int vision_libs_s2_barcode_contract(void);
int vision_libs_s2_math_contract(void);
int vision_libs_s2_draw_contract(void);
int vision_libs_s2_rgb888_draw_contract(void);
int vision_libs_s2_workspace_contract(void);
int vision_libs_s2_allocation_contract(void);
int vision_libs_s2_geometry_contract(void);
int vision_libs_s2_qr_contract(void);
int vision_libs_s2_detector_geometry_contract(void);
int vision_libs_s2_apriltag_contract(void);
#ifdef __cplusplus
}
#endif
#endif
