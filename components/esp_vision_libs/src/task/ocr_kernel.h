/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*evl_ocr_region_fn)(void *user, float x0, float y0, float x1, float y1, float score);
size_t evl_ocr_scratch_size(uint32_t width);
bool evl_ocr_scratch_size_checked(uint32_t width, size_t *out);
bool evl_ocr_regions(const int8_t *data, uint32_t width, uint32_t height, float scale,
                     float pixel_threshold, float score_threshold, float expansion,
                     void *scratch, evl_ocr_region_fn emit, void *user);
typedef struct {
    float score;
    size_t bytes, required_bytes, emitted;
} evl_ocr_text_result;

bool evl_ocr_text(const int8_t *data, size_t steps, size_t classes, float scale,
                  const uint8_t *dictionary, size_t dictionary_bytes,
                  uint8_t *text, size_t capacity, evl_ocr_text_result *result);
bool evl_ocr_dictionary_valid(const uint8_t *data, size_t bytes, size_t classes);
#ifdef __cplusplus
}
#endif
