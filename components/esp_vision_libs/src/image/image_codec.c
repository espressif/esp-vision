/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "codec_backend.h"
#include "evl_imlib_platform.h"
#include "evl_jpeg_decode_workspace.h"
#include "evl_port.h"
#include "validation_image.h"
#if ESP_VISION_LIBS_HAS_PNG_DECODE
#include "png_decode.h"
#include "png_preflight.h"
#endif
#include <limits.h>
#include <stdlib.h>

static bool ascii_space(uint8_t c)
{
    return c == 0x20 || (c >= 0x09 && c <= 0x0d);
}
static uint32_t read_le(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint32_t read_be(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static bool pnm_number(esp_vision_libs_bytes_view_t b, size_t *position, uint32_t *value)
{
    size_t p = *position;
    for (;;) {
        while (p < b.size_bytes && ascii_space(b.data[p])) {
            p++;
        }
        if (p < b.size_bytes && b.data[p] == '#') {
            while (p < b.size_bytes && b.data[p] != '\n' && b.data[p] != '\r') {
                p++;
            }
        } else {
            break;
        }
    }
    if (p == b.size_bytes || b.data[p] < '0' || b.data[p] > '9') {
        return false;
    }
    uint32_t n = 0;
    while (p < b.size_bytes && b.data[p] >= '0' && b.data[p] <= '9') {
        uint32_t digit = b.data[p++] - '0';
        if (n > (UINT32_MAX - digit) / 10) {
            return false;
        }
        n = n * 10 + digit;
    }
    if (p == b.size_bytes || !ascii_space(b.data[p])) {
        return false;
    }
    *position = p;
    *value = n;
    return true;
}
esp_vision_libs_status_t evl_codec_probe(esp_vision_libs_bytes_view_t b, bool geometry_only, esp_vision_libs_encoded_info_t *out)
{
    if (b.size_bytes >= 2 && b.data[0] == 'B' && b.data[1] == 'M') {
        if (b.size_bytes < 54) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        uint32_t declared = read_le(b.data + 2), offset = read_le(b.data + 10), dib = read_le(b.data + 14), w = read_le(b.data + 18), h = read_le(b.data + 22), compression = read_le(b.data + 30);
        unsigned bits = b.data[28] | b.data[29] << 8;
        if ((dib != 40 && dib != 52 && dib != 56 && dib != 108 && dib != 124) || b.data[26] != 1 || b.data[27] || offset > declared || declared > b.size_bytes || offset < 14 + dib) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        if (w & UINT32_C(0x80000000)) {
            w = 0U - w;
        }
        if (h & UINT32_C(0x80000000)) {
            h = 0U - h;
        }
        if ((bits != 8 && bits != 16 && bits != 24) || (compression != 0 && compression != 3)) {
            return ESP_VISION_LIBS_UNSUPPORTED;
        }
        uint64_t rows = ((uint64_t)w * bits + 31) / 32 * 4 * h;
        if (rows > declared - offset) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        *out = (esp_vision_libs_encoded_info_t) {
            ESP_VISION_LIBS_CODEC_BMP, w, h, bits == 8 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE
        };
    } else if (b.size_bytes >= 2 && b.data[0] == 'P' && (b.data[1] == '2' || b.data[1] == '3' || b.data[1] == '5' || b.data[1] == '6')) {
        uint32_t w, h, max;
        size_t position = 2;
        if (!pnm_number(b, &position, &w) || !pnm_number(b, &position, &h) || !pnm_number(b, &position, &max)) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        if (max != 255) {
            return ESP_VISION_LIBS_UNSUPPORTED;
        }
        *out = (esp_vision_libs_encoded_info_t) {
            ESP_VISION_LIBS_CODEC_PNM, w, h, b.data[1] == '2' || b.data[1] == '5' ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE
        };
    } else if (b.size_bytes >= 8 && !memcmp(b.data, "\211PNG\r\n\032\n", 8)) {
        if (b.size_bytes < 33 || read_be(b.data + 8) != 13 || memcmp(b.data + 12, "IHDR", 4)) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        *out = (esp_vision_libs_encoded_info_t) {
            ESP_VISION_LIBS_CODEC_PNG, read_be(b.data + 16), read_be(b.data + 20), b.data[25] == 0 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE
        };
    } else if (b.size_bytes >= 2 && b.data[0] == 0xff && b.data[1] == 0xd8) {
        bool found = false, scan = false;
        size_t p = 2;
        while (p < b.size_bytes) {
            if (b.data[p++] != 0xff) {
                return ESP_VISION_LIBS_BACKEND_ERROR;
            }
            while (p < b.size_bytes && b.data[p] == 0xff) {
                p++;
            }
            if (p == b.size_bytes) {
                return ESP_VISION_LIBS_BACKEND_ERROR;
            }
            unsigned marker = b.data[p++];
            if (marker == 0xd9) {
                break;
            }
            if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd8)) {
                continue;
            }
            if (b.size_bytes - p < 2) {
                return ESP_VISION_LIBS_BACKEND_ERROR;
            }
            size_t length = (size_t)b.data[p] << 8 | b.data[p + 1];
            if (length < 2 || length > b.size_bytes - p) {
                return ESP_VISION_LIBS_BACKEND_ERROR;
            }
            if (marker == 0xc0 || (geometry_only && !found && (marker == 0xc1 || marker == 0xc2))) {
                if (found || length < 8 || b.data[p + 2] != 8 || length != 8 + (size_t)b.data[p + 7] * 3) {
                    return ESP_VISION_LIBS_BACKEND_ERROR;
                }
                unsigned channels = b.data[p + 7];
                if (channels != 1 && channels != 3) {
                    return ESP_VISION_LIBS_UNSUPPORTED;
                }
                *out = (esp_vision_libs_encoded_info_t) {
                    ESP_VISION_LIBS_CODEC_JPEG, (uint32_t)b.data[p + 5] << 8 | b.data[p + 6], (uint32_t)b.data[p + 3] << 8 | b.data[p + 4], channels == 1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE
                };
                found = true;
            } else if (marker >= 0xc1 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) {
                return ESP_VISION_LIBS_UNSUPPORTED;
            }
            if (marker == 0xda) {
                scan = true;
                break;
            }
            p += length;
        }
        if (!found || !scan) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
    } else {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (!out->width || !out->height || out->width > 32767 || out->height > 32767) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    return ESP_VISION_LIBS_OK;
}
esp_vision_libs_status_t esp_vision_libs_image_probe(esp_vision_libs_bytes_view_t encoded, esp_vision_libs_encoded_info_t *out)
{
    if (!encoded.size_bytes || !evl_api_array(encoded.data, encoded.size_bytes, 1) || !evl_api_array(out, 1, sizeof(*out)) || evl_api_overlap(out, sizeof(*out), encoded.data, encoded.size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_encoded_info_t candidate;
    esp_vision_libs_status_t status = evl_codec_probe(encoded, true, &candidate);
    if (status == ESP_VISION_LIBS_OK) {
        *out = candidate;
    }
    return status;
}
esp_vision_libs_status_t esp_vision_libs_image_decode_workspace(
    const esp_vision_libs_encoded_info_t *info, esp_vision_libs_pixel_format_t format,
    size_t *workspace_bytes)
{
    if (!evl_api_array(info, 1, sizeof(*info)) ||
            (uintptr_t)info % _Alignof(esp_vision_libs_encoded_info_t) ||
            !evl_api_array(workspace_bytes, 1, sizeof(*workspace_bytes)) ||
            (uintptr_t)workspace_bytes % _Alignof(size_t) ||
            evl_api_overlap(info, sizeof(*info), workspace_bytes, sizeof(*workspace_bytes)) ||
            !evl_api_enum(info->codec, ESP_VISION_LIBS_CODEC_PNM) ||
            !info->width || !info->height || info->width > 32767 || info->height > 32767) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (format != ESP_VISION_LIBS_GRAY8 && format != ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (info->codec == ESP_VISION_LIBS_CODEC_PNG) {
#if ESP_VISION_LIBS_HAS_PNG_DECODE
        *workspace_bytes = 0;
        return ESP_VISION_LIBS_OK;
#else
        return ESP_VISION_LIBS_UNSUPPORTED;
#endif
    }
    if (info->codec != ESP_VISION_LIBS_CODEC_JPEG && format != info->decoded_format) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const size_t row_bytes = evl_image_row_bytes(info->width, format);
    if (info->height > SIZE_MAX / row_bytes) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    const size_t pixels = row_bytes * info->height;
    const bool fits = info->codec == ESP_VISION_LIBS_CODEC_JPEG ?
                      evl_jpeg_decode_workspace_bound(pixels, workspace_bytes) :
                      evl_native_scratch_bound(pixels, workspace_bytes);
    return fits ? ESP_VISION_LIBS_OK : ESP_VISION_LIBS_NO_MEMORY;
}

esp_vision_libs_status_t esp_vision_libs_image_decode(esp_vision_libs_context_t context, esp_vision_libs_bytes_view_t encoded, const esp_vision_libs_decode_config_t *config, esp_vision_libs_image_buffer_t *destination)
{
    if (!context || !encoded.size_bytes || encoded.size_bytes > INT_MAX || !evl_api_array(encoded.data, encoded.size_bytes, 1) || !evl_api_array(config, 1, sizeof(*config)) || !evl_api_enum(config->codec, ESP_VISION_LIBS_CODEC_PNM) || !evl_api_destination(destination) || evl_image_readonly_alias(destination, config, sizeof(*config)) || evl_image_readonly_alias(destination, encoded.data, encoded.size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config->codec == ESP_VISION_LIBS_CODEC_PNG &&
            (!config->png_background_set || evl_api_overlap(config, sizeof(*config), encoded.data, encoded.size_bytes) ||
             evl_api_overlap(destination, sizeof(*destination), config, sizeof(*config)) ||
             evl_api_overlap(destination, sizeof(*destination), encoded.data, encoded.size_bytes))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (destination->format != ESP_VISION_LIBS_GRAY8 && destination->format != ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (config->codec == ESP_VISION_LIBS_CODEC_PNG) {
#if ESP_VISION_LIBS_HAS_PNG_DECODE
        esp_vision_libs_status_t status = evl_context_enter(context);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
        uint32_t width, height;
        status = evl_png_preflight(encoded, &width, &height);
        if (status == ESP_VISION_LIBS_OK && (width != destination->width || height != destination->height)) {
            status = ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        if (status == ESP_VISION_LIBS_OK && !evl_image_capacity(destination)) {
            status = ESP_VISION_LIBS_BUFFER_TOO_SMALL;
        }
        if (status == ESP_VISION_LIBS_OK) {
            status = evl_png_decode_locked(context, encoded, destination, config->png_background);
        }
        evl_context_leave(context);
        return status;
#else
        return ESP_VISION_LIBS_UNSUPPORTED;
#endif
    }
    return evl_imlib_decode(context, encoded, config->codec, destination);
}
static bool evl_api_jpeg_encode_into(const esp_vision_libs_image_view_t *image, int quality,
                                     esp_vision_libs_subsampling_t subsampling,
                                     const esp_vision_libs_bytes_buffer_t *out)
{
    return evl_api_image(image) && quality >= 1 && quality <= 100 &&
           evl_api_enum(subsampling, ESP_VISION_LIBS_JPEG_420) &&
           evl_api_array(out, 1, sizeof(*out)) && out->capacity_bytes <= INT_MAX &&
           evl_api_output(out, sizeof(*out), out->data, out->capacity_bytes, 1) &&
           !evl_api_overlap(out, sizeof(*out), image, sizeof(*image)) &&
           !evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes) &&
           !evl_api_overlap(out->data, out->capacity_bytes, image, sizeof(*image)) &&
           !evl_api_overlap(out->data, out->capacity_bytes, image->data, image->size_bytes);
}

static esp_vision_libs_status_t jpeg_prepare_output(
    const esp_vision_libs_image_view_t *image, int quality,
    esp_vision_libs_subsampling_t subsampling, esp_vision_libs_bytes_buffer_t *out)
{
    if (!evl_api_jpeg_encode_into(image, quality, subsampling, out)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    out->size_bytes = out->required_bytes = 0;
    if (image->format != ESP_VISION_LIBS_GRAY8 && image->format != ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (image->stride_bytes != evl_image_row_bytes(image->width, image->format) ||
            (image->format == ESP_VISION_LIBS_RGB565_LE && (uintptr_t)image->data % _Alignof(uint16_t))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!out->capacity_bytes) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_libs_jpeg_encode_into(
    const esp_vision_libs_image_view_t *image, int quality,
    esp_vision_libs_subsampling_t subsampling, esp_vision_libs_bytes_buffer_t *out)
{
    esp_vision_libs_status_t status = jpeg_prepare_output(image, quality, subsampling, out);
    return status == ESP_VISION_LIBS_OK ? evl_imlib_jpeg_encode_into(image, quality, subsampling, out) : status;
}

#if !CONFIG_ESP_VISION_LIBS_P4_JPEG_ENCODER
esp_vision_libs_status_t esp_vision_libs_jpeg_encoder_create(size_t dma_bytes, esp_vision_libs_jpeg_encoder_t *out)
{
    if (!out) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = NULL;
    return evl_jpeg_dma_size_valid(dma_bytes) ? ESP_VISION_LIBS_UNSUPPORTED : ESP_VISION_LIBS_INVALID_ARGUMENT;
}

esp_vision_libs_status_t esp_vision_libs_jpeg_encoder_destroy(esp_vision_libs_jpeg_encoder_t *encoder)
{
    return encoder && !*encoder ? ESP_VISION_LIBS_OK : ESP_VISION_LIBS_INVALID_ARGUMENT;
}
#endif

esp_vision_libs_status_t esp_vision_libs_jpeg_encoder_encode_into(
    esp_vision_libs_jpeg_encoder_t encoder, const esp_vision_libs_image_view_t *image,
    int quality, esp_vision_libs_subsampling_t subsampling, esp_vision_libs_bytes_buffer_t *out)
{
    if (!encoder) {
        return esp_vision_libs_jpeg_encode_into(image, quality, subsampling, out);
    }
#if CONFIG_ESP_VISION_LIBS_P4_JPEG_ENCODER
    esp_vision_libs_status_t status = jpeg_prepare_output(image, quality, subsampling, out);
    return status == ESP_VISION_LIBS_OK ? evl_p4_jpeg_encode(encoder, image, quality, subsampling, out) : status;
#else
    return ESP_VISION_LIBS_INVALID_ARGUMENT;
#endif
}

static void *allocate_pixels(size_t bytes)
{
    void *data = evl_port_alloc(bytes, EVL_POOL_PSRAM);
    return data ? data : evl_port_alloc(bytes, EVL_POOL_INTERNAL);
}

bool evl_jpeg_reserve_output_valid(const esp_vision_libs_image_view_t *image,
                                   const esp_vision_libs_encode_config_t *config,
                                   const esp_vision_libs_bytes_buffer_t *out, const void *storage,
                                   size_t capacity, size_t requested)
{
    return capacity >= requested && capacity <= INT_MAX - 1024U &&
           evl_api_output(out, sizeof(*out), storage, capacity, 1) &&
           !evl_api_overlap(storage, capacity, image, sizeof(*image)) &&
           !evl_api_overlap(storage, capacity, image->data, image->size_bytes) &&
           !evl_api_overlap(storage, capacity, config, sizeof(*config));
}

#if defined(ESP_PLATFORM)
// Optional ESP-Vision firmware provider. Standalone Libs can use the same
// operation without linking ESP-Vision platform or driver code.
extern bool evl_port_jpeg_encode_direct(const esp_vision_libs_image_view_t *source, int quality,
                                        esp_vision_libs_subsampling_t subsampling,
                                        uint8_t **jpeg_buf, size_t *jpeg_size) __attribute__((weak));

static esp_vision_libs_status_t evl_jpeg_copy_encoded(
    const esp_vision_libs_image_view_t *image, const esp_vision_libs_encode_config_t *config,
    esp_vision_libs_jpeg_reserve_fn reserve, void *user, esp_vision_libs_bytes_buffer_t *out,
    uint8_t *jpeg, size_t size)
{
    void *storage = NULL;
    size_t capacity = 0;
    esp_vision_libs_status_t status = reserve(user, size, &storage, &capacity);
    if (status == ESP_VISION_LIBS_OK) {
        if (!evl_jpeg_reserve_output_valid(image, config, out, storage, capacity, size) ||
                evl_api_overlap(storage, capacity, jpeg, size)) {
            status = ESP_VISION_LIBS_INVALID_ARGUMENT;
        } else {
            memcpy(storage, jpeg, size);
            *out = (esp_vision_libs_bytes_buffer_t) {
                storage, capacity, size, size
            };
        }
    }
    free(jpeg);
    return status;
}
#endif

static esp_vision_libs_status_t evl_jpeg_encode_growing(
    const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_transform_config_t *transform, const esp_vision_libs_encode_config_t *config,
    esp_vision_libs_jpeg_reserve_fn reserve, void *user, esp_vision_libs_bytes_buffer_t *out,
    bool allow_firmware_hardware)
{
#if !defined(ESP_PLATFORM)
    (void)allow_firmware_hardware;
#endif
    if (!evl_api_image(image) || !evl_api_array(config, 1, sizeof(*config)) ||
            !evl_api_array(out, 1, sizeof(*out)) || !reserve ||
            config->codec != ESP_VISION_LIBS_CODEC_JPEG || config->quality < 1 || config->quality > 100 ||
            !evl_api_enum(config->subsampling, ESP_VISION_LIBS_JPEG_420) ||
            evl_api_overlap(out, sizeof(*out), image, sizeof(*image)) ||
            evl_api_overlap(out, sizeof(*out), config, sizeof(*config)) ||
            evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!transform) {
        if (roi) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        if (image->format == ESP_VISION_LIBS_RGB888) {
            return ESP_VISION_LIBS_UNSUPPORTED;
        }
#if defined(ESP_PLATFORM)
        uint8_t *jpeg;
        size_t size;
        if (allow_firmware_hardware && evl_port_jpeg_encode_direct &&
                evl_port_jpeg_encode_direct(image, config->quality, config->subsampling, &jpeg, &size)) {
            return evl_jpeg_copy_encoded(image, config, reserve, user, out, jpeg, size);
        }
#endif
        return evl_imlib_jpeg_encode_growing(image, NULL, NULL, config, reserve, user, out);
    }
    if (!evl_api_array(transform, 1, sizeof(*transform)) || !evl_api_roi(roi, image->width, image->height) ||
            !evl_api_transform(transform, image->width, image->height) ||
            evl_api_overlap(out, sizeof(*out), roi, sizeof(*roi)) ||
            evl_api_overlap(out, sizeof(*out), transform, sizeof(*transform))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const float width = (roi ? (uint32_t)roi->width : image->width) * transform->x_scale;
    const float height = (roi ? (uint32_t)roi->height : image->height) * transform->y_scale;
    if (width < 1 || height < 1 || width >= 32768 || height >= 32768 ||
            transform->aspect != ESP_VISION_LIBS_ASPECT_EXPLICIT || transform->center || !transform->black_background) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (transform->x_scale == 1 && transform->y_scale == 1 && transform->rgb_channel == -1 &&
            transform->alpha == 255 && !transform->mask && !transform->color_palette && !transform->alpha_palette &&
            !transform->transpose && !transform->mirror_x && !transform->mirror_y &&
            !transform->extract_channel_first && !transform->apply_palette_first &&
            evl_imlib_jpeg_can_borrow_rows(image)) {
        return evl_imlib_jpeg_encode_growing(image, roi, transform, config, reserve, user, out);
    }
    esp_vision_libs_image_buffer_t prepared = {
        .width = (uint32_t)(transform->transpose ? height : width),
        .height = (uint32_t)(transform->transpose ? width : height),
        .format = image->format <= ESP_VISION_LIBS_GRAY8 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE,
    };
    prepared.stride_bytes = evl_image_row_bytes(prepared.width, prepared.format);
    prepared.capacity_bytes = prepared.stride_bytes * prepared.height;
    prepared.data = allocate_pixels(prepared.capacity_bytes);
    if (!prepared.data) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    esp_vision_libs_status_t status = esp_vision_libs_image_transform(NULL, image, roi, transform, &prepared);
    if (status == ESP_VISION_LIBS_OK) {
        const esp_vision_libs_image_view_t view = {
            prepared.data, prepared.capacity_bytes, prepared.width, prepared.height, prepared.stride_bytes, prepared.format
        };
        status = evl_imlib_jpeg_encode_growing(&view, NULL, NULL, config, reserve, user, out);
    }
    evl_port_free(prepared.data);
    return status;
}

esp_vision_libs_status_t esp_vision_libs_jpeg_encode_growing(
    const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_transform_config_t *transform, const esp_vision_libs_encode_config_t *config,
    esp_vision_libs_jpeg_reserve_fn reserve, void *user, esp_vision_libs_bytes_buffer_t *out)
{
    return evl_jpeg_encode_growing(image, roi, transform, config, reserve, user, out, true);
}

static esp_vision_libs_status_t probe_transform_source(esp_vision_libs_bytes_view_t input,
                                                       esp_vision_libs_pixel_format_t format,
                                                       esp_vision_libs_encoded_info_t *info)
{
    if (format != ESP_VISION_LIBS_GRAY8 && format != ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_status_t status = esp_vision_libs_image_probe(input, info);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (info->codec != ESP_VISION_LIBS_CODEC_PNG && info->codec != ESP_VISION_LIBS_CODEC_JPEG) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    return ESP_VISION_LIBS_OK;
}

static esp_vision_libs_status_t decode_transform_pixels(esp_vision_libs_bytes_view_t input,
                                                        const esp_vision_libs_encoded_info_t *info,
                                                        esp_vision_libs_image_buffer_t *buffer)
{
    size_t workspace_bytes;
    esp_vision_libs_status_t status = esp_vision_libs_image_decode_workspace(info, buffer->format,
                                                                             &workspace_bytes);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    const esp_vision_libs_context_config_t resources = {
        .workspace_psram_bytes = workspace_bytes,
        .persistent_internal_limit = SIZE_MAX, .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX, .total_peak_psram_limit = SIZE_MAX,
        .allow_psram_fallback_to_internal = true,
    };
    esp_vision_libs_context_t context = NULL;
    status = esp_vision_libs_context_create(&resources, &context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    const esp_vision_libs_decode_config_t decode = {.codec = info->codec, .png_background_set = true};
    status = esp_vision_libs_image_decode(context, input, &decode, buffer);
    esp_vision_libs_status_t cleanup = esp_vision_libs_context_destroy(&context);
    return status == ESP_VISION_LIBS_OK ? cleanup : status;
}

static esp_vision_libs_status_t decode_for_transform(esp_vision_libs_bytes_view_t input,
                                                     const esp_vision_libs_encoded_info_t *info,
                                                     esp_vision_libs_pixel_format_t format, esp_vision_libs_image_view_t *view)
{
    const size_t stride = evl_image_row_bytes(info->width, format);
    if (info->height > SIZE_MAX / stride) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    const size_t bytes = stride * info->height;
    void *data = allocate_pixels(bytes);
    if (!data) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    esp_vision_libs_image_buffer_t buffer = {data, bytes, info->width, info->height, stride, format};
    const esp_vision_libs_status_t status = decode_transform_pixels(input, info, &buffer);
    if (status != ESP_VISION_LIBS_OK) {
        evl_port_free(data);
        return status;
    }
    *view = (esp_vision_libs_image_view_t) {
        data, bytes, info->width, info->height, stride, format
    };
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t esp_vision_libs_image_transform_encoded(
    esp_vision_libs_bytes_view_t input, esp_vision_libs_pixel_format_t working_format,
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_transform_config_t *transform,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!evl_api_destination(destination) ||
            evl_api_overlap(destination, sizeof(*destination), input.data, input.size_bytes) ||
            (destination->data != input.data &&
             evl_api_overlap(destination->data, destination->capacity_bytes, input.data, input.size_bytes))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_encoded_info_t info;
    esp_vision_libs_status_t status = probe_transform_source(input, working_format, &info);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (info.codec == ESP_VISION_LIBS_CODEC_JPEG &&
            destination->format == working_format && destination->data != input.data &&
            destination->width == info.width && destination->height == info.height &&
            evl_api_roi(roi, info.width, info.height) &&
            (!roi || (roi->x == 0 && roi->y == 0 && (uint32_t)roi->width == info.width && (uint32_t)roi->height == info.height)) &&
            evl_api_array(transform, 1, sizeof(*transform)) && evl_api_transform(transform, info.width, info.height) &&
            !evl_image_readonly_alias(destination, transform, sizeof(*transform)) &&
            (!roi || !evl_image_readonly_alias(destination, roi, sizeof(*roi))) &&
            transform->x_scale == 1 && transform->y_scale == 1 && transform->rgb_channel == -1 &&
            transform->interpolation == ESP_VISION_LIBS_NEAREST &&
            transform->alpha == 255 && !transform->mask && !transform->color_palette && !transform->alpha_palette &&
            !transform->transpose && !transform->mirror_x && !transform->mirror_y && !transform->center &&
            !transform->extract_channel_first && !transform->apply_palette_first && transform->black_background &&
            transform->aspect == ESP_VISION_LIBS_ASPECT_EXPLICIT) {
        // The decoder commits only after it has validated and reconstructed every pixel.
        return decode_transform_pixels(input, &info, destination);
    }
    esp_vision_libs_image_view_t decoded;
    status = decode_for_transform(input, &info, working_format, &decoded);
    if (status == ESP_VISION_LIBS_OK) {
        status = esp_vision_libs_image_transform(NULL, &decoded, roi, transform, destination);
        evl_port_free((void *)decoded.data);
    }
    return status;
}

esp_vision_libs_status_t esp_vision_libs_jpeg_transcode_growing(
    esp_vision_libs_bytes_view_t input, esp_vision_libs_pixel_format_t working_format,
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_transform_config_t *transform,
    const esp_vision_libs_encode_config_t *config,
    esp_vision_libs_jpeg_reserve_fn reserve, void *user, esp_vision_libs_bytes_buffer_t *out)
{
    if (evl_api_overlap(out, sizeof(*out), input.data, input.size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_encoded_info_t info;
    esp_vision_libs_status_t status = probe_transform_source(input, working_format, &info);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    esp_vision_libs_image_view_t decoded;
    status = decode_for_transform(input, &info, working_format, &decoded);
    if (status == ESP_VISION_LIBS_OK) {
        status = evl_jpeg_encode_growing(&decoded, roi, transform, config, reserve, user, out, false);
        evl_port_free((void *)decoded.data);
    }
    return status;
}

esp_vision_libs_status_t esp_vision_libs_image_encode(esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *image, const esp_vision_libs_encode_config_t *config, esp_vision_libs_bytes_buffer_t *out)
{
    if (!context || !evl_api_image(image) || !evl_api_array(config, 1, sizeof(*config)) || !out || !evl_api_output(out, sizeof(*out), out->data, out->capacity_bytes, 1) || !evl_api_enum(config->codec, ESP_VISION_LIBS_CODEC_PNM) || !evl_api_enum(config->subsampling, ESP_VISION_LIBS_JPEG_420) || (config->codec == ESP_VISION_LIBS_CODEC_JPEG ? (config->quality < 1 || config->quality > 100) : (config->quality != 0 || config->subsampling != ESP_VISION_LIBS_JPEG_AUTO))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (evl_api_overlap(out, sizeof(*out), image, sizeof(*image)) || evl_api_overlap(out, sizeof(*out), image->data, image->size_bytes) || evl_api_overlap(out, sizeof(*out), config, sizeof(*config)) || evl_api_overlap(out->data, out->capacity_bytes, image, sizeof(*image)) || evl_api_overlap(out->data, out->capacity_bytes, image->data, image->size_bytes) || evl_api_overlap(out->data, out->capacity_bytes, config, sizeof(*config))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    out->size_bytes = out->required_bytes = 0;
    if (config->codec == ESP_VISION_LIBS_CODEC_PNG || image->format > ESP_VISION_LIBS_RGB565_LE || (config->codec == ESP_VISION_LIBS_CODEC_JPEG && image->format == ESP_VISION_LIBS_GRAY1)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    return evl_imlib_encode(context, image, config, out);
}
