/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef VISION_LIBS_S2_FAMILY_CONTRACT_H
#define VISION_LIBS_S2_FAMILY_CONTRACT_H
#include "esp_vision_libs/model/model.h"
#include "esp_vision_libs/task/tracking.h"
#include "esp_vision_libs/task/ocr.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef enum {
    S2_ESPDET, S2_PEDESTRIAN, S2_YOLO11, S2_POSE, S2_OCR_DET, S2_OCR_REC
} s2_family_t;
typedef struct {
    esp_vision_libs_model_config_t model;
    esp_vision_libs_preprocess_config_t preprocess;
    s2_family_t family;
    esp_vision_libs_bytes_view_t dictionary;
} s2_family_config_t;
/* The caller provides one pinned, readable model and a fixed image. This runner
 * compares raw output bytes with direct ESP-DL independently of Libs, then
 * exercises the selected public family. It does not invent an accuracy oracle
 * for a family whose positive-image baseline has not been recorded. */
int vision_libs_s2_espdl_family_contract(const char *name,
                                         const s2_family_config_t *config, const esp_vision_libs_image_view_t *image);
int vision_libs_s2_tracker_reference(const esp_vision_libs_tracker_config_t *config,
                                     const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi,
                                     const float *thresholds, size_t count, esp_vision_libs_track_result_t *results);
int vision_libs_s2_tracker_contract(const esp_vision_libs_tracker_config_t *config,
                                    const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi);
#ifdef __cplusplus
}
#endif
#endif
