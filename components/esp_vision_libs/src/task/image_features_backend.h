/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_IMAGE_FEATURES_BACKEND_H
#define EVL_IMAGE_FEATURES_BACKEND_H
#include "evl_image.h"
#include "image_feature_result.h"
#include "esp_vision_libs/task/blob.h"
#include "esp_vision_libs/task/geometry.h"
#include "esp_vision_libs/task/tag.h"
#include "esp_vision_libs/task/template.h"
#include "esp_vision_libs/task/barcode.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_vision_libs_status_t evl_imlib_feature_run(esp_vision_libs_context_t, feature_op_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_rect_t *, const void *, size_t, void *, const esp_vision_libs_image_view_t *, esp_vision_libs_bytes_buffer_t *);
esp_vision_libs_status_t evl_imlib_feature_run_reserved(esp_vision_libs_context_t context, feature_op_t operation,
                                                        const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi,
                                                        const void *config, size_t config_size, void *out, esp_vision_libs_bytes_buffer_t *payload,
                                                        evl_feature_reservation_t *reservation);
esp_vision_libs_status_t evl_imlib_blobs_run(esp_vision_libs_context_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_rect_t *, const esp_vision_libs_blobs_config_t *, const esp_vision_libs_blob_callbacks_t *, esp_vision_libs_blob_buffer_t *, esp_vision_libs_u32_buffer_t *);
esp_vision_libs_status_t evl_imlib_blobs_each(esp_vision_libs_context_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_rect_t *, const esp_vision_libs_blobs_config_t *, const esp_vision_libs_blob_callbacks_t *, esp_vision_libs_blob_result_fn, void *);

#ifdef __cplusplus
}
#endif
#endif /* EVL_IMAGE_FEATURES_BACKEND_H */
