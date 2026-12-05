/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "codec_backend.h"
#include "evl_image_internal.h"
#include "file_utils.h"
#include "validation_core.h"
#ifdef ESP_VISION_LIBS_P4_JPEG_DECODE_DIAGNOSTIC
#include "decode_diagnostic.h"
#endif
#include <limits.h>

bool evl_native_jpeg_compress_rows(image_t *source, size_t stride, image_t *encoded,
                                   int quality, bool realloc, jpeg_subsampling_t subsampling);

typedef struct {
    esp_vision_libs_bytes_view_t encoded;
    const esp_vision_libs_image_view_t *image;
    const esp_vision_libs_encode_config_t *encode;
    esp_vision_libs_image_buffer_t *destination;
    esp_vision_libs_bytes_buffer_t *out;
    esp_vision_libs_encoded_info_t info;
    esp_vision_libs_codec_t decode_codec;
} codec_args_t;
static image_t image_allocate(uint32_t w, uint32_t h, pixformat_t format, bool clear)
{
    image_t image = {.w = (int)w, .h = (int)h, .pixfmt = format};
    size_t bytes = (size_t)w * h * (format == PIXFORMAT_RGB565 ? 2 : 1);
    if (bytes > UINT32_MAX) {
        evl_native_fail(ESP_VISION_LIBS_NO_MEMORY);
    }
    image.data = clear ? fb_alloc0((uint32_t)bytes, FB_ALLOC_NO_HINT) :
                 fb_alloc((uint32_t)bytes, FB_ALLOC_NO_HINT);
    return image;
}
static esp_vision_libs_status_t decode_preflight(codec_args_t *a)
{
    esp_vision_libs_status_t status = evl_codec_probe(a->encoded, false, &a->info);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (a->info.codec != a->decode_codec || a->info.width != a->destination->width || a->info.height != a->destination->height) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (a->decode_codec == ESP_VISION_LIBS_CODEC_JPEG && !esp_vision_libs_jpeg_validate(a->encoded.data, a->encoded.size_bytes, a->info.width, a->info.height)) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }

    return evl_image_capacity(a->destination) ? ESP_VISION_LIBS_OK : ESP_VISION_LIBS_BUFFER_TOO_SMALL;
}

#ifdef ESP_VISION_LIBS_P4_JPEG_DECODE_DIAGNOSTIC
typedef struct {
    codec_args_t codec;
    jpeg_decoder_handle_t engine;
} jpeg_diagnostic_args_t;

static esp_vision_libs_status_t decode_diagnostic(evl_imlib_scope_t *scope, void *opaque)
{
    (void)scope;
    jpeg_diagnostic_args_t *args = opaque;
    codec_args_t *a = &args->codec;
    const esp_vision_libs_status_t status = decode_preflight(a);
    return status == ESP_VISION_LIBS_OK ?
           evl_jpeg_p4_decode_validated(args->engine, a->encoded, &a->info, a->destination) : status;
}

esp_vision_libs_status_t evl_jpeg_p4_decode_diagnostic(
    esp_vision_libs_context_t context, jpeg_decoder_handle_t engine,
    esp_vision_libs_bytes_view_t encoded, esp_vision_libs_image_buffer_t *destination)
{
    if (!context || !engine || !encoded.size_bytes || encoded.size_bytes > INT_MAX ||
            !evl_api_array(encoded.data, encoded.size_bytes, 1) || !evl_api_destination(destination) ||
            evl_image_readonly_alias(destination, encoded.data, encoded.size_bytes)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (destination->format != ESP_VISION_LIBS_GRAY8 && destination->format != ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    jpeg_diagnostic_args_t args = {
        .codec = {.encoded = encoded, .destination = destination, .decode_codec = ESP_VISION_LIBS_CODEC_JPEG},
        .engine = engine,
    };
    return evl_native_execute(context, decode_diagnostic, &args);
}
#endif

static esp_vision_libs_status_t decode_execute(evl_imlib_scope_t *scope, void *opaque)
{
    (void)scope;
    codec_args_t *a = opaque;
    const esp_vision_libs_status_t status = decode_preflight(a);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    const pixformat_t destination_format = evl_image_pixformat(a->destination->format);
    image_t decoded;
    if (a->info.codec == ESP_VISION_LIBS_CODEC_JPEG) {
        // The decoder initializes its output and can write the requested format directly.
        decoded = image_allocate(a->info.width, a->info.height, destination_format, false);
        image_t encoded = {.w = decoded.w, .h = decoded.h, .pixfmt = PIXFORMAT_JPEG, .size = (uint32_t)a->encoded.size_bytes, .data = (void *)a->encoded.data};
        jpeg_decompress(&decoded, &encoded);
    } else {
        decoded = image_allocate(a->info.width, a->info.height,
                                 evl_image_pixformat(a->info.decoded_format), true);
        file_t input = {.input = a->encoded.data, .length = a->encoded.size_bytes};
        image_t geometry = {0};
        if (a->info.codec == ESP_VISION_LIBS_CODEC_BMP) {
            bmp_read_settings_t settings = {0};
            bmp_read_geometry(&input, &geometry, NULL, &settings);
            if (geometry.w != decoded.w || geometry.h != decoded.h || geometry.pixfmt != decoded.pixfmt) {
                return ESP_VISION_LIBS_BACKEND_ERROR;
            }
            bmp_read_pixels(&input, &decoded, decoded.h, &settings);
        } else {
            ppm_read_settings_t settings = {0};
            ppm_read_geometry(&input, &geometry, NULL, &settings);
            if (geometry.w != decoded.w || geometry.h != decoded.h || geometry.pixfmt != decoded.pixfmt) {
                return ESP_VISION_LIBS_BACKEND_ERROR;
            }
            ppm_read_pixels(&input, &decoded, decoded.h, &settings);
        }
    }
    if (decoded.pixfmt != destination_format) {
        image_t converted = image_allocate(a->info.width, a->info.height, destination_format, true);
        imlib_draw_image(&converted, &decoded, 0, 0, 1, 1, NULL, -1, 256, NULL, NULL, 0, NULL, NULL, NULL, NULL);
        decoded = converted;
    }
    evl_image_commit(&decoded, a->destination, NULL);
    return ESP_VISION_LIBS_OK;
}
static jpeg_subsampling_t jpeg_subsampling(esp_vision_libs_subsampling_t subsampling)
{
    switch (subsampling) {
    case ESP_VISION_LIBS_JPEG_444:
        return JPEG_SUBSAMPLING_444;
    case ESP_VISION_LIBS_JPEG_422:
        return JPEG_SUBSAMPLING_422;
    case ESP_VISION_LIBS_JPEG_420:
        return JPEG_SUBSAMPLING_420;
    default:
        return JPEG_SUBSAMPLING_AUTO;
    }
}

esp_vision_libs_status_t evl_imlib_jpeg_encode_into(const esp_vision_libs_image_view_t *image, int quality, esp_vision_libs_subsampling_t subsampling, esp_vision_libs_bytes_buffer_t *out)
{
    if (!evl_imlib_try_lock()) {
        return ESP_VISION_LIBS_BUSY;
    }
    image_t source = {
        .w = (int)image->width, .h = (int)image->height,
        .pixfmt = evl_image_pixformat(image->format), .data = (void *)image->data,
    };
    image_t encoded = {
        .w = source.w, .h = source.h, .pixfmt = PIXFORMAT_JPEG,
        .data = out->data, .size = (uint32_t)out->capacity_bytes,
    };
    bool overflow = jpeg_compress(&source, &encoded, quality, false, jpeg_subsampling(subsampling));
    evl_imlib_unlock();
    if (overflow) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    out->size_bytes = out->required_bytes = encoded.size;
    return ESP_VISION_LIBS_OK;
}

typedef struct {
    const esp_vision_libs_image_view_t *image;
    const esp_vision_libs_rect_t *roi;
    const esp_vision_libs_transform_config_t *transform;
    const esp_vision_libs_encode_config_t *config;
    esp_vision_libs_jpeg_reserve_fn reserve;
    void *user;
    esp_vision_libs_bytes_buffer_t *out;
    void *data;
    size_t capacity;
    bool direct;
} growing_jpeg_t;

static esp_vision_libs_status_t grow_jpeg(void *user, size_t minimum, void **data, size_t *capacity)
{
    growing_jpeg_t *a = user;
    if (minimum > INT_MAX - 1024U) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    if (minimum > a->capacity) {
        size_t requested = a->capacity + a->capacity / 2;
        if (requested < minimum || requested > INT_MAX - 1024U) {
            requested = minimum;
        }
        void *storage = NULL;
        size_t reserved = 0;
        esp_vision_libs_status_t status = a->reserve(a->user, requested, &storage, &reserved);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
        if (!evl_jpeg_reserve_output_valid(a->image, a->config, a->out, storage, reserved, requested) ||
                (a->roi && evl_api_overlap(storage, reserved, a->roi, sizeof(*a->roi))) ||
                (a->transform && evl_api_overlap(storage, reserved, a->transform, sizeof(*a->transform)))) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        a->data = storage;
        a->capacity = reserved;
    }
    *data = a->data;
    *capacity = a->capacity;
    return ESP_VISION_LIBS_OK;
}

static esp_vision_libs_status_t encode_growing(evl_imlib_scope_t *scope, void *opaque)
{
    (void)scope;
    growing_jpeg_t *a = opaque;
    image_t source = {
        .w = a->image->width, .h = a->image->height,
        .pixfmt = evl_image_pixformat(a->image->format), .data = (void *)a->image->data,
    };
    size_t stride = a->image->stride_bytes;
    if (!a->direct) {
        source = evl_image_stage(a->image);
        stride = evl_image_row_bytes(source.w, a->image->format);
    } else if (a->roi) {
        const size_t step = a->image->format == ESP_VISION_LIBS_RGB565_LE ? 2 : 1;
        source.data += (size_t)a->roi->y * stride + (size_t)a->roi->x * step;
        source.w = a->roi->width;
        source.h = a->roi->height;
    }
    void *data = NULL;
    size_t capacity = 0;
    esp_vision_libs_status_t status = grow_jpeg(a, 1024, &data, &capacity);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    evl_native_growing_buffer(data, grow_jpeg, a);
    image_t encoded = {
        .w = source.w, .h = source.h, .pixfmt = PIXFORMAT_JPEG,
        .size = (uint32_t)capacity, .data = data,
    };
    if (evl_native_jpeg_compress_rows(&source, stride, &encoded, a->config->quality, true,
                                      jpeg_subsampling(a->config->subsampling))) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    *a->out = (esp_vision_libs_bytes_buffer_t) {
        encoded.data, a->capacity, encoded.size, encoded.size
    };
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t evl_imlib_jpeg_encode_growing(
    const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_transform_config_t *transform, const esp_vision_libs_encode_config_t *config,
    esp_vision_libs_jpeg_reserve_fn reserve, void *user, esp_vision_libs_bytes_buffer_t *out)
{
    const size_t row = evl_image_row_bytes(image->width, image->format);
    const bool direct = evl_imlib_jpeg_can_borrow_rows(image) ||
                        (image->stride_bytes == row && !((uintptr_t)image->data % _Alignof(uint32_t)));
    size_t workspace = 0;
    if (!direct && !evl_native_scratch_bound(row * image->height, &workspace)) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    growing_jpeg_t args = {
        .image = image, .roi = roi, .transform = transform, .config = config,
        .reserve = reserve, .user = user, .out = out, .direct = direct,
    };
    return evl_native_execute_temporary(workspace, false, encode_growing, &args);
}

static esp_vision_libs_status_t encode_execute(evl_imlib_scope_t *scope, void *opaque)
{
    codec_args_t *a = opaque;
    const bool direct = a->encode->codec == ESP_VISION_LIBS_CODEC_JPEG &&
                        evl_imlib_jpeg_can_borrow_rows(a->image) &&
                        !evl_context_overlaps(evl_imlib_context(scope), a->image->data, a->image->size_bytes);
    image_t source = direct ? (image_t) {
        .w = a->image->width, .h = a->image->height, .pixfmt = evl_image_pixformat(a->image->format),
        .data = (void *)a->image->data
} : evl_image_stage(a->image);
    if (source.pixfmt == PIXFORMAT_BINARY) {
        image_t gray = image_allocate(source.w, source.h, PIXFORMAT_GRAYSCALE, true);
        imlib_draw_image(&gray, &source, 0, 0, 1, 1, NULL, -1, 256, NULL, NULL, 0, NULL, NULL, NULL, NULL);
        source = gray;
    }
    if (a->encode->codec == ESP_VISION_LIBS_CODEC_JPEG) {
        image_t encoded = {.w = source.w, .h = source.h, .pixfmt = PIXFORMAT_JPEG, .size = 1024, .data = m_malloc(1024)};
        const size_t stride = direct ? a->image->stride_bytes : evl_image_row_bytes(source.w, a->image->format);
        if (evl_native_jpeg_compress_rows(&source, stride, &encoded, a->encode->quality, true,
                                          jpeg_subsampling(a->encode->subsampling))) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        a->out->required_bytes = encoded.size;
        if (encoded.size > a->out->capacity_bytes) {
            return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
        }
        memcpy(a->out->data, encoded.data, encoded.size);
        a->out->size_bytes = encoded.size;
    } else {
        rectangle_t roi = {0, 0, source.w, source.h};
        file_t sink = {0};
        if (a->encode->codec == ESP_VISION_LIBS_CODEC_BMP) {
            bmp_write_subimg(&source, (const char *)&sink, &roi);
        } else {
            ppm_write_subimg(&source, (const char *)&sink, &roi);
        }
        a->out->required_bytes = sink.position;
        if (sink.position > a->out->capacity_bytes) {
            return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
        }
        sink.output = a->out->data;
        sink.capacity = a->out->capacity_bytes;
        if (a->encode->codec == ESP_VISION_LIBS_CODEC_BMP) {
            bmp_write_subimg(&source, (const char *)&sink, &roi);
        } else {
            ppm_write_subimg(&source, (const char *)&sink, &roi);
        }
        a->out->size_bytes = sink.position;
    }
    return ESP_VISION_LIBS_OK;
}
esp_vision_libs_status_t evl_imlib_decode(esp_vision_libs_context_t context, esp_vision_libs_bytes_view_t encoded, esp_vision_libs_codec_t codec, esp_vision_libs_image_buffer_t *destination)
{
    codec_args_t a = {.encoded = encoded, .destination = destination, .decode_codec = codec};
    return evl_native_execute(context, decode_execute, &a);
}

esp_vision_libs_status_t evl_imlib_encode(esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *image, const esp_vision_libs_encode_config_t *config, esp_vision_libs_bytes_buffer_t *out)
{
    codec_args_t a = {.image = image, .encode = config, .out = out};
    return evl_native_execute(context, encode_execute, &a);
}
