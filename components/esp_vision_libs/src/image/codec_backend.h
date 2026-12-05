/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_CODEC_BACKEND_H
#define EVL_CODEC_BACKEND_H
#include "esp_vision_libs/image/codec.h"
#include "evl_image.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_vision_libs_status_t evl_codec_probe(esp_vision_libs_bytes_view_t encoded, bool geometry_only, esp_vision_libs_encoded_info_t *out);
esp_vision_libs_status_t evl_imlib_decode(esp_vision_libs_context_t context, esp_vision_libs_bytes_view_t encoded, esp_vision_libs_codec_t codec, esp_vision_libs_image_buffer_t *destination);
esp_vision_libs_status_t evl_imlib_encode(esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *image, const esp_vision_libs_encode_config_t *config, esp_vision_libs_bytes_buffer_t *out);
static inline bool evl_imlib_jpeg_can_borrow_rows(const esp_vision_libs_image_view_t *image)
{
    return image->format == ESP_VISION_LIBS_GRAY8 ||
           (image->format == ESP_VISION_LIBS_RGB565_LE &&
            !(((uintptr_t)image->data | image->stride_bytes) % _Alignof(uint16_t)));
}
esp_vision_libs_status_t evl_imlib_jpeg_encode_growing(
    const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_transform_config_t *transform, const esp_vision_libs_encode_config_t *config,
    esp_vision_libs_jpeg_reserve_fn reserve, void *user, esp_vision_libs_bytes_buffer_t *out);
bool evl_jpeg_reserve_output_valid(const esp_vision_libs_image_view_t *image,
                                   const esp_vision_libs_encode_config_t *config,
                                   const esp_vision_libs_bytes_buffer_t *out, const void *storage,
                                   size_t capacity, size_t requested);
esp_vision_libs_status_t evl_imlib_jpeg_encode_into(const esp_vision_libs_image_view_t *image, int quality, esp_vision_libs_subsampling_t subsampling, esp_vision_libs_bytes_buffer_t *out);

#ifdef __cplusplus
}
#endif
#endif /* EVL_CODEC_BACKEND_H */
