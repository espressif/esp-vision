/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/image/codec.h
 * @details Functions require ESP_VISION_LIBS_HAS_CODEC. PNG decoding additionally requires
 *     ESP_VISION_LIBS_HAS_PNG_DECODE; PNG probing remains available without it. PNG output is
 *     GRAY8/RGB565_LE and requires an explicit background even for opaque input. PNG encoding is
 *     unavailable. Libs neither mounts storage nor opens image paths; all encoded image data is
 *     passed as byte views.
 * @brief In-memory image probing, decoding, and encoding.
 */
#ifndef ESP_VISION_LIBS_CODEC_H
#define ESP_VISION_LIBS_CODEC_H

#include "esp_vision_libs_context.h"
#include "esp_vision_libs/image/transform.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ESP_VISION_LIBS_CODEC_JPEG = 0,
    ESP_VISION_LIBS_CODEC_PNG = 1,
    ESP_VISION_LIBS_CODEC_BMP = 2,
    ESP_VISION_LIBS_CODEC_PNM = 3
} esp_vision_libs_codec_t;

typedef enum {
    ESP_VISION_LIBS_JPEG_AUTO = 0,
    ESP_VISION_LIBS_JPEG_444 = 1,
    ESP_VISION_LIBS_JPEG_422 = 2,
    ESP_VISION_LIBS_JPEG_420 = 3
} esp_vision_libs_subsampling_t;

typedef struct {
    esp_vision_libs_codec_t codec;
    uint32_t width, height;
    esp_vision_libs_pixel_format_t decoded_format;
} esp_vision_libs_encoded_info_t;

typedef struct {
    esp_vision_libs_codec_t codec;
    /* PNG requires an explicit, non-premultiplied RGB8 background, even for
     * opaque input. Other codecs do not read these fields. */
    bool png_background_set;
    esp_vision_libs_color_t png_background;
} esp_vision_libs_decode_config_t;

typedef struct {
    esp_vision_libs_codec_t codec;
    uint32_t quality;
    esp_vision_libs_subsampling_t subsampling;
} esp_vision_libs_encode_config_t;

#if ESP_VISION_LIBS_HAS_CODEC
/**
 * @brief Reserve encoder output owned by the caller. Preserve prior bytes on growth.
 *
 * Storage remains caller-owned on all outcomes. A failed reserve preserves
 * the previous storage. The callback must return normally and not reenter
 * the codec. Output must not overlap input, configuration or descriptors.
 * @param[in] user Caller-provided state.
 * @param[in] minimum_bytes Minimum writable capacity requested by the encoder.
 * @param[out] data Writable storage on success.
 * @param[out] capacity_bytes Capacity of the returned storage, at least minimum_bytes on success.
 * @return ESP_VISION_LIBS_OK on success, or an error from esp_vision_libs_status_t.
 */
typedef esp_vision_libs_status_t (*esp_vision_libs_jpeg_reserve_fn)(
    void *user, size_t minimum_bytes, void **data, size_t *capacity_bytes);

/**
 * @brief Encode JPEG once and expose the caller-owned grown output on success.
 *
 * A NULL transform encodes the full raw input directly. A non-NULL transform
 * may prepare the given ROI before encoding within the library. On error the
 * caller may release any storage acquired by reserve. The result descriptor
 * is updated only on success.
 * @param[in] image Borrowed image descriptor and readable pixels.
 * @param[in] roi Optional source-image rectangle. NULL selects the full image. A rectangle
 *     requires a transform.
 * @param[in] transform Optional image transform configuration, borrowed for the call.
 * @param[in] config JPEG quality, subsampling and codec selection.
 * @param[in] reserve Required callback that reserves or grows storage owned by the caller.
 * @param[in] user Caller state passed to reserve, or NULL.
 * @param[out] out Required descriptor for the final storage pointer, capacity and encoded size.
 * @return ESP_VISION_LIBS_OK on success, or an error from esp_vision_libs_status_t.
 */
esp_vision_libs_status_t esp_vision_libs_jpeg_encode_growing(
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_transform_config_t *transform,
    const esp_vision_libs_encode_config_t *config,
    esp_vision_libs_jpeg_reserve_fn reserve, void *user,
    esp_vision_libs_bytes_buffer_t *out);

/**
 * @brief Decode JPEG or PNG, then transform into caller-owned pixels.
 *
 * PNG uses a black background. Input bytes may share the destination pixels' base address.
 * @param[in] input Borrowed encoded bytes.
 * @param[in] working_format GRAY8 or RGB565_LE format used for decoded pixels before transformation.
 * @param[in] roi Optional rectangle in decoded coordinates. NULL selects the full image.
 * @param[in] transform Required image transform configuration, borrowed for the call.
 * @param[in,out] destination Caller-owned writable pixel buffer sized for the transformed image.
 * @return ESP_VISION_LIBS_OK on success, or an error from esp_vision_libs_status_t.
 */
esp_vision_libs_status_t esp_vision_libs_image_transform_encoded(
    esp_vision_libs_bytes_view_t input, esp_vision_libs_pixel_format_t working_format,
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_transform_config_t *transform,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Decode JPEG or PNG, then encode JPEG using caller-owned growing output.
 *
 * The output follows the ownership and error rules of @ref esp_vision_libs_jpeg_encode_growing.
 * PNG uses a black background.
 * @param[in] input Borrowed encoded bytes.
 * @param[in] working_format GRAY8 or RGB565_LE format used for decoded pixels before encoding.
 * @param[in] roi Optional rectangle in decoded coordinates. NULL selects the full image.
 *     A rectangle requires a transform.
 * @param[in] transform Optional image transform configuration, borrowed for the call.
 * @param[in] config JPEG quality, subsampling and codec selection.
 * @param[in] reserve Required callback that reserves or grows storage owned by the caller.
 * @param[in] user Caller state passed to reserve, or NULL.
 * @param[out] out Required descriptor for the final storage pointer, capacity and encoded size.
 * @return ESP_VISION_LIBS_OK on success, or an error from esp_vision_libs_status_t.
 */
esp_vision_libs_status_t esp_vision_libs_jpeg_transcode_growing(
    esp_vision_libs_bytes_view_t input, esp_vision_libs_pixel_format_t working_format,
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_transform_config_t *transform,
    const esp_vision_libs_encode_config_t *config,
    esp_vision_libs_jpeg_reserve_fn reserve, void *user, esp_vision_libs_bytes_buffer_t *out);

/* Lightweight format recognition; success does not prove decodability or
 * validate PNG CRC. Any failure leaves the output descriptor unchanged. */
/**
 * @brief Recognize an encoded image and inspect its dimensions without full decoding.
 *     JPEG geometry also accepts 8-bit extended-sequential and progressive frames.
 * @param[in] encoded Borrowed encoded bytes, kept readable and unchanged during the call.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_probe(
    esp_vision_libs_bytes_view_t encoded,
    esp_vision_libs_encoded_info_t *out);

/**
 * @brief Size an empty context workspace for decoded pixels in the requested format.
 * @details Supports JPEG, enabled PNG, and BMP/PNM with a matching decoded format.
 *     PNG returns zero workspace; its decoder allocations still use the context heap budget.
 * @param[in] info Geometry and format from esp_vision_libs_image_probe().
 * @param[in] format Requested GRAY8 or RGB565_LE destination format.
 * @param[out] workspace_bytes Alignment-safe upper bound, written on success.
 * @return ESP_VISION_LIBS_OK if sized, ESP_VISION_LIBS_INVALID_ARGUMENT for an invalid descriptor,
 *     ESP_VISION_LIBS_UNSUPPORTED for an unavailable format, or ESP_VISION_LIBS_NO_MEMORY on size overflow.
 */
esp_vision_libs_status_t esp_vision_libs_image_decode_workspace(
    const esp_vision_libs_encoded_info_t *info,
    esp_vision_libs_pixel_format_t format,
    size_t *workspace_bytes);

/* PNG outputs GRAY8 or RGB565_LE. APNG yields only its default image. Any
 * failure makes the output unusable; after decoding starts it may be partial. */
/**
 * @brief Decode an in-memory image into caller-owned pixels.
 * @details With CONFIG_ESP_VISION_LIBS_HW_JPEG_DECODER, compatible baseline JPEGs use
 *     the ESP32-P4 or ESP32-S31 decoder by default. RGB565 output uses full-range JPEG YCbCr
 *     conversion. Pixel values can differ from software.
 *     JPEG output is staged in the context workspace. Hardware failures retry in
 *     software before committing any pixels. IDF driver allocations are external.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] encoded Borrowed encoded bytes, kept readable and unchanged during the call.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[in,out] destination Caller-owned writable pixels with explicit capacity, dimensions,
 *     stride and format.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_decode(
    esp_vision_libs_context_t context,
    esp_vision_libs_bytes_view_t encoded,
    const esp_vision_libs_decode_config_t *config,
    esp_vision_libs_image_buffer_t *destination);

/**
 * @brief Encode an image into caller-owned bytes; PNG encoding is unsupported.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_image_encode(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_encode_config_t *config,
    esp_vision_libs_bytes_buffer_t *out);

/* Write JPEG directly into caller storage. Both Gray8 and RGB565_LE must be
 * tightly packed; RGB565_LE also requires natural uint16_t alignment. Quality
 * is 1..100 and output capacity cannot exceed INT_MAX. The output descriptor
 * and output storage must not overlap each other, the input descriptor, or the
 * input pixels. No context, allocation or copy is needed.
 * Failure of initial argument validation leaves output lengths unchanged.
 * After validation, failures leave both lengths zero and may modify output
 * bytes. BUFFER_TOO_SMALL does not report the required size. Use image_encode
 * when the exact size is needed. Concurrent imlib use can return BUSY. */
/**
 * @brief Encode a tightly packed GRAY8/RGB565_LE image directly into fixed storage.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] quality JPEG quality from 1 through 100.
 * @param[in] subsampling JPEG sampling mode; AUTO lets the encoder select a supported mode.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_jpeg_encode_into(
    const esp_vision_libs_image_view_t *image,
    int quality,
    esp_vision_libs_subsampling_t subsampling,
    esp_vision_libs_bytes_buffer_t *out);

/** @brief Opaque, reusable JPEG engine. Serialize destruction with all callers. */
typedef struct esp_vision_libs_jpeg_encoder *esp_vision_libs_jpeg_encoder_t;

/**
 * @brief Create an optional accelerator for repeated fixed-buffer encodes.
 *
 * Requires CONFIG_ESP_VISION_LIBS_P4_JPEG_ENCODER on ESP32-P4 or ESP32-S31.
 * The handle owns one engine and a private, cache-aligned PSRAM bitstream
 * buffer until destroyed.
 * Neither allocation is charged to an image context. No input copy is made.
 * @param[in] dma_bytes Output scratch capacity in bytes, from 1024 through
 *     2^28 - 128. The allocation includes an extra 1024 bytes for older
 *     drivers and can be rounded up to a cache line.
 * @param[out] out Handle storage, set to NULL on failure.
 * @return OK, UNSUPPORTED if disabled, INVALID_ARGUMENT, NO_MEMORY or BACKEND_ERROR.
 */
esp_vision_libs_status_t esp_vision_libs_jpeg_encoder_create(
    size_t dma_bytes, esp_vision_libs_jpeg_encoder_t *out);

/**
 * @brief Encode with optional hardware and the same buffer and error rules as
 *     @ref esp_vision_libs_jpeg_encode_into.
 *
 * A NULL handle, ineligible input or failed hardware operation uses software.
 * Hardware borrows 16-byte aligned DMA-capable PSRAM for complete GRAY8
 * (8x8) or RGB565_LE (4:2:0 or 4:2:2) MCUs. JPEG bytes and decoded colors can differ from
 * software. The caller output needs no DMA alignment and owns the result.
 * @param[in] encoder Live handle or NULL for software only.
 * @param[in] image Borrowed packed pixels.
 * @param[in] quality JPEG quality from 1 through 100.
 * @param[in] subsampling JPEG sampling mode, including AUTO.
 * @param[in,out] out Fixed caller storage and result lengths.
 * @return Same statuses as jpeg_encode_into, including BUSY for concurrent use.
 */
esp_vision_libs_status_t esp_vision_libs_jpeg_encoder_encode_into(
    esp_vision_libs_jpeg_encoder_t encoder,
    const esp_vision_libs_image_view_t *image,
    int quality,
    esp_vision_libs_subsampling_t subsampling,
    esp_vision_libs_bytes_buffer_t *out);

/**
 * @brief Release a reusable JPEG encoder.
 * @param[in,out] encoder Handle storage, cleared on success. A NULL handle is allowed.
 * @return OK, INVALID_ARGUMENT, BUSY or BACKEND_ERROR.
 */
esp_vision_libs_status_t esp_vision_libs_jpeg_encoder_destroy(esp_vision_libs_jpeg_encoder_t *encoder);

/* Validate supported 8-bit Huffman JPEG structure and tables. Expected width
 * and height must be 1..65535 and match the SOF0/1/2 dimensions; 1..4 image
 * components are accepted and EOI must end the input. Entropy is not decoded:
 * true does not guarantee decodability, and false can mean a valid unsupported
 * JPEG. */
/**
 * @brief Validate supported Huffman JPEG structure without decoding entropy data.
 * @param[in] data Borrowed JPEG bytes.
 * @param[in] size Number of readable bytes in data.
 * @param[in] width Expected JPEG width, 1..65535.
 * @param[in] height Expected JPEG height, 1..65535.
 * @return true when the requested check succeeds, otherwise false; see the function and file
 *     restrictions.
 */
bool esp_vision_libs_jpeg_validate(
    const uint8_t *data,
    size_t size,
    uint32_t width,
    uint32_t height);

#endif // ESP_VISION_LIBS_HAS_CODEC
#ifdef __cplusplus
}
#endif
#endif // ESP_VISION_LIBS_CODEC_H
