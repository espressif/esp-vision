/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "py_libs_io.h"
#include "py_libs.h"
#include "esp_vision_libs/image/codec.h"
#include "esp_vision_image_compat.h"
#include "file_utils.h"
#include "py/runtime.h"
#include <strings.h>

static void py_libs_check_extension(const image_t *image, const char *path)
{
    const char *extension = strrchr(path, '.');
    if (!extension) {
        return;
    }
    if (!strcasecmp(extension, ".bmp") && (image->pixfmt == PIXFORMAT_JPEG || image->is_bayer)) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("Image is not BMP!"));
    }
    if (!strcasecmp(extension, ".ppm") && image->pixfmt != PIXFORMAT_RGB565) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("Image is not PPM!"));
    }
    if (!strcasecmp(extension, ".pgm") && image->pixfmt != PIXFORMAT_GRAYSCALE) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("Image is not PGM!"));
    }
    if (!strcasecmp(extension, ".raw") && !image->is_bayer) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("Image is not BAYER!"));
    }
}

void py_libs_load_image(image_t *image, const char *path)
{
    file_t file = {0};
    file_guard_t guard;
    file_guard_begin(&guard, &file);
    file_open(&file, path, false, FA_READ | FA_OPEN_EXISTING);
    size_t size = file_size(&file);
    uint8_t *data = m_new(uint8_t, size);
    file_read(&file, data, size);
    file_close(&file);
    nlr_pop_jump_callback(false);
    esp_vision_libs_bytes_view_t bytes = {data, size};
    esp_vision_libs_encoded_info_t info;
    esp_vision_libs_status_t status = esp_vision_libs_image_probe(bytes, &info);
    if (status == ESP_VISION_LIBS_UNSUPPORTED) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("Unsupported image file format"));
    }
    if (status == ESP_VISION_LIBS_BACKEND_ERROR) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("Invalid image file"));
    }
    py_libs_check(status);
    *image = (image_t) {
        .w = info.width, .h = info.height,
        .pixfmt = info.codec == ESP_VISION_LIBS_CODEC_JPEG ? PIXFORMAT_JPEG :
                  info.decoded_format == ESP_VISION_LIBS_GRAY8 ? PIXFORMAT_GRAYSCALE : PIXFORMAT_RGB565
    };
    py_libs_check_extension(image, path);
    if (info.codec == ESP_VISION_LIBS_CODEC_JPEG) {
        image->size = size;
        image->_raw = image->data = data;
        return;
    }
    size_t workspace;
    status = esp_vision_libs_image_decode_workspace(&info, info.decoded_format, &workspace);
    if (status == ESP_VISION_LIBS_UNSUPPORTED) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("Unsupported image file format"));
    }
    py_libs_check(status);
    image_alloc(image, image_size(image));
    esp_vision_libs_image_buffer_t destination = py_libs_buffer(image);
    esp_vision_libs_decode_config_t config = {.codec = info.codec, .png_background_set = true, .png_background = {0, 0, 0}};
    esp_vision_libs_context_t context = py_libs_context(workspace);
    status = esp_vision_libs_image_decode(context, bytes, &config, &destination);
    if (status == ESP_VISION_LIBS_BACKEND_ERROR || status == ESP_VISION_LIBS_UNSUPPORTED) {
        py_libs_finish(context, ESP_VISION_LIBS_OK);
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("Cannot decode image file"));
    }
    py_libs_finish(context, status);
}

static void write_bytes(const char *path, const void *data, size_t size)
{
    file_t file = {0};
    file_guard_t guard;
    file_guard_begin(&guard, &file);
    file_open(&file, path, false, FA_WRITE | FA_CREATE_ALWAYS);
    file_write(&file, data, size);
    file_close(&file);
    nlr_pop_jump_callback(false);
}

void py_libs_save_image(image_t *image, const char *path, const rectangle_t *roi, int quality)
{
    const char *extension = strrchr(path, '.');
    bool jpeg = extension && (!strcasecmp(extension, ".jpg") || !strcasecmp(extension, ".jpeg"));
    bool png = extension && !strcasecmp(extension, ".png");
    bool raw = extension && !strcasecmp(extension, ".raw");
    bool bmp = extension && !strcasecmp(extension, ".bmp");
    bool pgm = extension && !strcasecmp(extension, ".pgm");
    bool ppm = extension && !strcasecmp(extension, ".ppm");
    if (!jpeg && !png && !raw && !bmp && !pgm && !ppm) {
        const char *suffix = image->pixfmt == PIXFORMAT_JPEG ? ".jpg" : image->pixfmt == PIXFORMAT_PNG ? ".png" :
                             image->is_bayer ? ".raw" : ".bmp";
        char *expanded = m_new(char, strlen(path) + 5);
        strcpy(expanded, path);
        strcat(expanded, suffix);
        py_libs_save_image(image, expanded, roi, quality);
        return;
    }
    if (raw) {
        if (!image->is_bayer) {
            mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("Image is not RAW"));
        }
        write_bytes(path, image->data, image_size(image));
        return;
    }
    if (png) {
        if (image->pixfmt != PIXFORMAT_PNG) {
            mp_raise_msg(&mp_type_RuntimeError, MP_ERROR_TEXT("PNG encoder is not enabled"));
        }
        write_bytes(path, image->data, image->size);
        return;
    }
    if (jpeg) {
        const bool crop = roi->x || roi->y || roi->w != image->w || roi->h != image->h;
        if (!crop && image->pixfmt == PIXFORMAT_JPEG) {
            write_bytes(path, image->data, image->size);
            return;
        }
        image_t encoded = {.w = roi->w, .h = roi->h, .pixfmt = PIXFORMAT_JPEG};
        esp_vision_libs_transform_config_t transform;
        if (crop) {
            transform = py_libs_transform(IMAGE_HINT_BLACK_BACKGROUND, 1, 1, -1, 255, NULL, NULL);
        }
        py_libs_encode(image, &encoded, crop ? roi : NULL, crop ? &transform : NULL, quality, JPEG_SUBSAMPLING_AUTO);
        write_bytes(path, encoded.data, encoded.size);
        return;
    }
    if ((bmp && (image->is_compressed || image->is_bayer)) ||
            (ppm && image->pixfmt != PIXFORMAT_RGB565) || (pgm && image->pixfmt != PIXFORMAT_GRAYSCALE)) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("Image format does not match file extension"));
    }
    image_t cropped = {.w = roi->w, .h = roi->h, .pixfmt = image->pixfmt};
    image_alloc(&cropped, image_size(&cropped));
    esp_vision_libs_transform_config_t transform = py_libs_transform(IMAGE_HINT_BLACK_BACKGROUND, 1, 1, -1, 255, NULL, NULL);
    py_libs_render(&cropped, image, roi, &transform);
    esp_vision_libs_image_view_t source = py_libs_image(&cropped);
    esp_vision_libs_encode_config_t config = {.codec = bmp ? ESP_VISION_LIBS_CODEC_BMP : ESP_VISION_LIBS_CODEC_PNM};
    esp_vision_libs_bytes_buffer_t output = {0};
    esp_vision_libs_context_t context = py_libs_context(py_libs_workspace(&cropped));
    esp_vision_libs_status_t status = esp_vision_libs_image_encode(context, &source, &config, &output);
    py_libs_finish(context, status == ESP_VISION_LIBS_BUFFER_TOO_SMALL ? ESP_VISION_LIBS_OK : status);
    output.capacity_bytes = output.required_bytes;
    output.data = m_new(uint8_t, output.capacity_bytes);
    context = py_libs_context(py_libs_workspace(&cropped));
    py_libs_finish(context, esp_vision_libs_image_encode(context, &source, &config, &output));
    write_bytes(path, output.data, output.size_bytes);
}
