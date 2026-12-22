/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "py_libs.h"
#include "py_image_view.h"
#include "py/runtime.h"
#include "py/binary.h"
#include "esp_heap_caps.h"
#include "ev_memory.h"
#include "jpeg.h"
#include "esp_vision_image_compat.h"
#include "omv_common.h"

void py_libs_check(esp_vision_libs_status_t status)
{
    switch (status) {
    case ESP_VISION_LIBS_OK:
        return;
    case ESP_VISION_LIBS_NO_MEMORY:
    case ESP_VISION_LIBS_BUFFER_TOO_SMALL:
        mp_raise_msg(&mp_type_MemoryError, MP_ERROR_TEXT("Libs workspace or output capacity exhausted"));
    case ESP_VISION_LIBS_INVALID_ARGUMENT:
        mp_raise_ValueError(MP_ERROR_TEXT("Invalid Libs argument"));
    case ESP_VISION_LIBS_UNSUPPORTED:
        mp_raise_msg(&mp_type_NotImplementedError, MP_ERROR_TEXT("Unsupported Libs operation or format"));
    case ESP_VISION_LIBS_BUSY:
        mp_raise_msg(&mp_type_RuntimeError, MP_ERROR_TEXT("Libs resource is busy"));
    default:
        mp_raise_msg_varg(&mp_type_RuntimeError, MP_ERROR_TEXT("Libs operation failed (%d)"), (int)status);
    }
}

static void py_libs_check_dma_headroom(esp_vision_memory_dma_headroom_t headroom)
{
    if (headroom == ESP_VISION_MEMORY_DMA_HEADROOM_LOW_TOTAL) {
        mp_raise_msg(&mp_type_MemoryError, MP_ERROR_TEXT("Image workspace fallback leaves too little free internal DMA memory"));
    }
    if (headroom == ESP_VISION_MEMORY_DMA_HEADROOM_SMALL_BLOCK) {
        mp_raise_msg(&mp_type_MemoryError, MP_ERROR_TEXT("Image workspace fallback leaves too small a contiguous internal DMA block"));
    }
}

static esp_vision_libs_context_t py_libs_create_context(size_t workspace_bytes, bool allow_internal_fallback)
{
    esp_vision_libs_context_config_t config = {
        .workspace_psram_bytes = workspace_bytes,
        .persistent_internal_limit = SIZE_MAX,
        .persistent_psram_limit = SIZE_MAX,
        .total_peak_internal_limit = SIZE_MAX,
        .total_peak_psram_limit = SIZE_MAX,
        // The zero-workspace compatibility path can still make small
        // operation-specific allocations. Models always stay on PSRAM policy.
        .allow_psram_fallback_to_internal = allow_internal_fallback && !workspace_bytes,
    };
    esp_vision_libs_context_t context = NULL;
    esp_vision_libs_status_t status = esp_vision_libs_context_create(&config, &context);
    if (status == ESP_VISION_LIBS_NO_MEMORY && workspace_bytes && allow_internal_fallback) {
        py_libs_check_dma_headroom(esp_vision_memory_dma_headroom());
        config.workspace_psram_bytes = 0;
        config.workspace_internal_bytes = workspace_bytes;
        // Several compatibility operators address their scratch through the
        // PSRAM slot, including when the workspace is explicitly internal.
        config.allow_psram_fallback_to_internal = true;
        status = esp_vision_libs_context_create(&config, &context);
        if (status == ESP_VISION_LIBS_OK) {
            esp_vision_memory_dma_headroom_t headroom = esp_vision_memory_dma_headroom();
            if (headroom != ESP_VISION_MEMORY_DMA_HEADROOM_OK) {
                py_libs_finish(context, ESP_VISION_LIBS_OK);
                py_libs_check_dma_headroom(headroom);
            }
        }
    }
    py_libs_check(status);
    return context;
}

esp_vision_libs_context_t py_libs_context(size_t workspace_bytes)
{
    return py_libs_create_context(workspace_bytes, true);
}

esp_vision_libs_context_t py_libs_psram_context(size_t workspace_bytes)
{
    return py_libs_create_context(workspace_bytes, false);
}

void py_libs_finish(esp_vision_libs_context_t context, esp_vision_libs_status_t status)
{
    esp_vision_libs_status_t cleanup = esp_vision_libs_context_destroy(&context);
    py_libs_check(status == ESP_VISION_LIBS_OK ? cleanup : status);
}

esp_vision_libs_image_view_t py_libs_image(const image_t *image)
{
    esp_vision_libs_image_view_t view;
    if (!py_image_borrow_pixels(image, &view)) {
        mp_raise_ValueError(MP_ERROR_TEXT("Expected uncompressed image"));
    }
    return view;
}

esp_vision_libs_image_buffer_t py_libs_buffer(const image_t *image)
{
    esp_vision_libs_image_view_t view = py_libs_image(image);
    return (esp_vision_libs_image_buffer_t) {
        image->data, view.size_bytes, view.width, view.height, view.stride_bytes, view.format
    };
}

esp_vision_libs_image_view_t py_libs_buffer_view(const esp_vision_libs_image_buffer_t *buffer)
{
    esp_vision_libs_image_view_t view;
    py_libs_check(esp_vision_libs_image_buffer_as_view(buffer, buffer->capacity_bytes, &view));
    return view;
}

esp_vision_libs_color_t py_libs_color(const image_t *image, int native)
{
    if (image->pixfmt == PIXFORMAT_RGB565) {
        return (esp_vision_libs_color_t) {
            COLOR_RGB565_TO_R8(native), COLOR_RGB565_TO_G8(native), COLOR_RGB565_TO_B8(native)
        };
    }
    uint8_t gray = image->pixfmt == PIXFORMAT_BINARY ? ((native & 1) ? 255 : 0) : (native & 255);
    return (esp_vision_libs_color_t) {
        gray, gray, gray
    };
}

size_t py_libs_workspace(const image_t *image)
{
    size_t bytes = py_libs_image(image).size_bytes;
    if (bytes > (SIZE_MAX - 512 * 1024) / 4) {
        mp_raise_msg(&mp_type_MemoryError, MP_ERROR_TEXT("Image workspace too large"));
    }
    return bytes * 4 + 512 * 1024;
}

size_t py_libs_filter_workspace(esp_vision_libs_filter_workspace_kind_t kind, const image_t *image,
                                uint32_t radius, const esp_vision_libs_image_view_t *mask)
{
    const esp_vision_libs_image_view_t source = py_libs_image(image);
    size_t bytes;
    py_libs_check(esp_vision_libs_image_filter_workspace(kind, &source, radius, mask, &bytes));
    return bytes;
}

/* OpenMV uses 16-bit fields; widen them into the Libs 32-bit rectangle. */
esp_vision_libs_rect_t py_libs_roi(const rectangle_t *roi)
{
    return (esp_vision_libs_rect_t) {
        roi->x, roi->y, roi->w, roi->h
    };
}

esp_vision_libs_thresholds_t py_libs_thresholds(const list_t *list, bool invert, esp_vision_libs_threshold_t items[32], const struct image *image)
{
    if (list->size > SIZE_MAX / sizeof(*items)) {
        mp_raise_msg(&mp_type_MemoryError, MP_ERROR_TEXT("Threshold array too large"));
    }
    if (list->size > 32) {
        // The returned descriptor roots this GC allocation for the synchronous
        // call. Allocate before creating a native context; small lists use the
        // caller's stack storage and do not allocate another array.
        items = m_new(esp_vision_libs_threshold_t, list->size);
    }
    size_t i = 0;
    int l_max = image->pixfmt == PIXFORMAT_RGB565 ? 100 : image->pixfmt == PIXFORMAT_BINARY ? 1 : 255;
    for (const list_lnk_t *node = list->head; node; node = node->next) {
        const color_thresholds_list_lnk_data_t *t = (const void *)node->data;
        esp_vision_libs_threshold_t value = {
            {t->LMin, 0, 0}, {IM_MIN(t->LMax, l_max), 0, 0}
        };
        if (value.low[0] > value.high[0]) {
            // Keep the threshold's code position and inversion with the Libs
            // canonical empty predicate when no value in this format can match.
            value = (esp_vision_libs_threshold_t) {
                {1, 0, 0}, {0, 0, 0}
            };
        } else if (image->pixfmt == PIXFORMAT_RGB565) {
            value.low[1] = t->AMin; value.high[1] = t->AMax;
            value.low[2] = t->BMin; value.high[2] = t->BMax;
        }
        items[i++] = value;
    }
    return (esp_vision_libs_thresholds_t) {
        items, i, invert
    };
}

#include "esp_vision_libs/image/codec.h"

esp_vision_libs_transform_config_t py_libs_transform(uint32_t hint, float x_scale, float y_scale,
                                                     int channel, int alpha, const uint16_t *palette,
                                                     const uint8_t *alpha_palette)
{
    return (esp_vision_libs_transform_config_t) {
        .x_scale = fabsf(x_scale), .y_scale = fabsf(y_scale),
        .interpolation = (hint & IMAGE_HINT_BICUBIC) ? ESP_VISION_LIBS_BICUBIC :
                         (hint & IMAGE_HINT_BILINEAR) ? ESP_VISION_LIBS_BILINEAR :
                         (hint & IMAGE_HINT_AREA) ? ESP_VISION_LIBS_AREA : ESP_VISION_LIBS_NEAREST,
                         .mirror_x = ((hint & IMAGE_HINT_HMIRROR) != 0) ^ (x_scale < 0),
                         .mirror_y = ((hint & IMAGE_HINT_VFLIP) != 0) ^ (y_scale < 0),
                         .transpose = (hint & IMAGE_HINT_TRANSPOSE) != 0, .center = (hint & IMAGE_HINT_CENTER) != 0,
                         .black_background = (hint & IMAGE_HINT_BLACK_BACKGROUND) != 0,
                         .extract_channel_first = (hint & IMAGE_HINT_EXTRACT_RGB_CHANNEL_FIRST) != 0,
                         .apply_palette_first = (hint & IMAGE_HINT_APPLY_COLOR_PALETTE_FIRST) != 0,
                         .aspect = (hint & IMAGE_HINT_SCALE_ASPECT_IGNORE) ? ESP_VISION_LIBS_ASPECT_IGNORE :
                                   (hint & IMAGE_HINT_SCALE_ASPECT_EXPAND) ? ESP_VISION_LIBS_ASPECT_EXPAND :
                                   (hint & IMAGE_HINT_SCALE_ASPECT_KEEP) ? ESP_VISION_LIBS_ASPECT_KEEP : ESP_VISION_LIBS_ASPECT_EXPLICIT,
                                   .rgb_channel = channel, .alpha = alpha, .color_palette = palette, .color_palette_count = palette ? 256 : 0,
                                   .alpha_palette = alpha_palette, .alpha_palette_count = alpha_palette ? 256 : 0,
    };
}

const image_t *py_libs_decode(const image_t *source, image_t *decoded)
{
    if (!source->is_compressed) {
        return source;
    }
    esp_vision_libs_bytes_view_t bytes = {source->data, source->size};
    esp_vision_libs_encoded_info_t info;
    py_libs_check(esp_vision_libs_image_probe(bytes, &info));
    *decoded = (image_t) {
        .w = info.width, .h = info.height,
        .pixfmt = source->is_color ? PIXFORMAT_RGB565 : PIXFORMAT_GRAYSCALE
    };
    size_t workspace;
    esp_vision_libs_pixel_format_t format = source->is_color ? ESP_VISION_LIBS_RGB565_LE : ESP_VISION_LIBS_GRAY8;
    esp_vision_libs_status_t status = esp_vision_libs_image_decode_workspace(&info, format, &workspace);
    if (status == ESP_VISION_LIBS_UNSUPPORTED) {
        workspace = py_libs_workspace(decoded);
    } else {
        py_libs_check(status);
    }
    image_alloc(decoded, image_size(decoded));
    esp_vision_libs_image_buffer_t destination = py_libs_buffer(decoded);
    esp_vision_libs_decode_config_t config = {.codec = info.codec, .png_background_set = true, .png_background = {0, 0, 0}};
    esp_vision_libs_context_t context = py_libs_context(workspace);
    py_libs_finish(context, esp_vision_libs_image_decode(context, bytes, &config, &destination));
    return decoded;
}

esp_vision_libs_context_t py_libs_draw_context(const esp_vision_libs_image_buffer_t *destination)
{
    // The outline query uses the same rasterizer and layout as the other non-mask shapes.
    size_t workspace_bytes;
    py_libs_check(esp_vision_libs_draw_rectangle_workspace(destination, &workspace_bytes));
    return py_libs_context(workspace_bytes);
}

esp_vision_libs_context_t py_libs_mask_context(const esp_vision_libs_image_buffer_t *destination)
{
    size_t workspace_bytes;
    py_libs_check(esp_vision_libs_image_mask_workspace(destination, &workspace_bytes));
    return py_libs_context(workspace_bytes);
}

void py_libs_draw_segments(image_t *image, const esp_vision_libs_segment_t *segments,
                           size_t count, int color, int thickness)
{
    if (thickness <= 0) {
        return;
    }
    esp_vision_libs_image_buffer_t destination = py_libs_buffer(image);
    const esp_vision_libs_draw_config_t style = {py_libs_color(image, color), thickness, false};
    esp_vision_libs_context_t context = py_libs_draw_context(&destination);
    esp_vision_libs_status_t status = ESP_VISION_LIBS_OK;
    for (size_t i = 0; i < count && status == ESP_VISION_LIBS_OK; ++i) {
        status = esp_vision_libs_draw_line(context, &destination, &segments[i], &style);
    }
    py_libs_finish(context, status);
}

void py_libs_draw_line(image_t *image, int x0, int y0, int x1, int y1, int color, int thickness)
{
    const esp_vision_libs_segment_t line = {{x0, y0}, {x1, y1}};
    py_libs_draw_segments(image, &line, 1, color, thickness);
}
void py_libs_draw_circle(image_t *image, int x, int y, int radius, int color, int thickness, bool fill)
{
    if ((!fill && thickness <= 0) || radius < 0) {
        return;
    }
    esp_vision_libs_circle_geometry_t circle = {x, y, radius};
    esp_vision_libs_draw_config_t style = {py_libs_color(image, color), thickness > 0 ? thickness : 1, fill};
    PY_LIBS_DRAW(esp_vision_libs_draw_circle, image, &circle, &style);
}
void py_libs_draw_rectangle(image_t *image, int x, int y, int w, int h, int color, int thickness, bool fill)
{
    if ((!fill && thickness <= 0) || w <= 0 || h <= 0) {
        return;
    }
    esp_vision_libs_rect_t rect = {x, y, w, h};
    esp_vision_libs_draw_config_t style = {py_libs_color(image, color), thickness > 0 ? thickness : 1, fill};
    esp_vision_libs_image_buffer_t destination = py_libs_buffer(image);
    size_t workspace_bytes = 0;
    if (!fill) {
        py_libs_check(esp_vision_libs_draw_rectangle_workspace(&destination, &workspace_bytes));
    }
    esp_vision_libs_context_t context = py_libs_context(workspace_bytes);
    py_libs_finish(context, esp_vision_libs_draw_rectangle(context, &destination, &rect, &style));
}
void py_libs_draw_ellipse(image_t *image, int x, int y, int rx, int ry, int rotation, int color, int thickness, bool fill)
{
    if ((!fill && thickness <= 0) || rx < 0 || ry < 0) {
        return;
    }
    esp_vision_libs_ellipse_geometry_t ellipse = {x, y, rx, ry, rotation};
    esp_vision_libs_draw_config_t style = {py_libs_color(image, color), thickness > 0 ? thickness : 1, fill};
    PY_LIBS_DRAW(esp_vision_libs_draw_ellipse, image, &ellipse, &style);
}

void py_libs_render(image_t *destination, const image_t *source, const rectangle_t *roi,
                    const esp_vision_libs_transform_config_t *config)
{
    esp_vision_libs_image_buffer_t buffer = py_libs_buffer(destination);
    esp_vision_libs_rect_t area = py_libs_roi(roi);
    if (source->is_compressed) {
        esp_vision_libs_bytes_view_t input = {source->data, source->size};
        esp_vision_libs_pixel_format_t working_format = source->is_color ? ESP_VISION_LIBS_RGB565_LE : ESP_VISION_LIBS_GRAY8;
        if (source->pixfmt == PIXFORMAT_JPEG &&
                (destination->pixfmt == PIXFORMAT_GRAYSCALE || config->color_palette)) {
            // The legacy renderer uses JPEG luma directly for grayscale and palette indices.
            // An explicit channel selection instead requires a color decode.
            working_format = config->rgb_channel == -1 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE;
        }
        py_libs_check(esp_vision_libs_image_transform_encoded(input, working_format, &area, config, &buffer));
        return;
    }
    esp_vision_libs_image_view_t view = py_libs_image(source);
    py_libs_check(esp_vision_libs_image_transform(NULL, &view, &area, config, &buffer));
}

typedef struct {
    void *raw, *data;
    size_t capacity, allocation;
    mp_obj_t exception;
} py_jpeg_output_t;

static esp_vision_libs_status_t reserve_jpeg(void *user, size_t minimum, void **data, size_t *capacity)
{
    py_jpeg_output_t *output = user;
    const size_t aligned_size = OMV_ALIGN_TO(minimum, OMV_CACHE_LINE_SIZE);
    const size_t allocation = aligned_size + OMV_CACHE_LINE_SIZE - 1;
    const size_t offset = (uintptr_t)output->data - (uintptr_t)output->raw;
    nlr_buf_t nlr;
    if (nlr_push(&nlr)) {
        output->exception = MP_OBJ_FROM_PTR(nlr.ret_val);
        return ESP_VISION_LIBS_CALLBACK_ERROR;
    }
    void *raw = output->raw ?
                m_renew_maybe(uint8_t, output->raw, output->allocation, allocation, true) :
                m_malloc_maybe(allocation);
    nlr_pop();
    if (!raw) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    void *aligned = (void *)OMV_ALIGN_TO(raw, OMV_CACHE_LINE_SIZE);
    if (output->capacity && aligned != (uint8_t *)raw + offset) {
        memmove(aligned, (uint8_t *)raw + offset, output->capacity);
    }
    output->raw = raw;
    output->data = aligned;
    output->capacity = aligned_size;
    output->allocation = allocation;
    *data = aligned;
    *capacity = aligned_size;
    return ESP_VISION_LIBS_OK;
}

static esp_vision_libs_encode_config_t jpeg_config(int quality, int subsampling)
{
    return (esp_vision_libs_encode_config_t) {
        .codec = ESP_VISION_LIBS_CODEC_JPEG, .quality = quality,
        .subsampling = subsampling == JPEG_SUBSAMPLING_444 ? ESP_VISION_LIBS_JPEG_444 :
                       subsampling == JPEG_SUBSAMPLING_422 ? ESP_VISION_LIBS_JPEG_422 :
                       subsampling == JPEG_SUBSAMPLING_420 ? ESP_VISION_LIBS_JPEG_420 : ESP_VISION_LIBS_JPEG_AUTO,
    };
}

mp_obj_t py_libs_jpeg_into(const image_t *source, int quality, int subsampling, mp_obj_t out)
{
    if (!mp_obj_is_type(out, &mp_type_bytearray) && !mp_obj_is_type(out, &mp_type_memoryview)) {
        mp_raise_TypeError(MP_ERROR_TEXT("JPEG out requires a writable bytearray or memoryview"));
    }
    mp_buffer_info_t target;
    mp_get_buffer_raise(out, &target, MP_BUFFER_WRITE);
    if (target.typecode != BYTEARRAY_TYPECODE && target.typecode != 'B' && target.typecode != 'b') {
        mp_raise_TypeError(MP_ERROR_TEXT("JPEG out requires a byte buffer"));
    }
    const esp_vision_libs_image_view_t view = py_libs_image(source);
    const uintptr_t src = (uintptr_t)view.data, dst = (uintptr_t)target.buf;
    if (!target.len || !target.buf || (src <= dst ? dst - src < view.size_bytes : src - dst < target.len)) {
        mp_raise_ValueError(MP_ERROR_TEXT("JPEG out must be nonempty and separate from the source"));
    }
    const esp_vision_libs_encode_config_t config = jpeg_config(quality, subsampling);
    esp_vision_libs_bytes_buffer_t output = {.data = target.buf, .capacity_bytes = target.len};
    esp_vision_libs_status_t status = esp_vision_jpeg_encode_into(&view, &config, &output);
    if (status == ESP_VISION_LIBS_BUFFER_TOO_SMALL) {
        mp_raise_ValueError(MP_ERROR_TEXT("JPEG out buffer too small"));
    }
    py_libs_check(status);
    return mp_obj_new_int_from_uint(output.size_bytes);
}

size_t py_libs_encode(const image_t *source, image_t *encoded, const rectangle_t *roi,
                      const esp_vision_libs_transform_config_t *transform, int quality, int subsampling)
{
    if (encoded->pixfmt == PIXFORMAT_PNG) {
        mp_raise_msg(&mp_type_RuntimeError, MP_ERROR_TEXT("PNG encoder is not enabled"));
    }
    esp_vision_libs_encode_config_t config = jpeg_config(quality, subsampling);
    esp_vision_libs_rect_t area = roi ? py_libs_roi(roi) : (esp_vision_libs_rect_t) {
        0
    };
    esp_vision_libs_bytes_buffer_t output = {0};
    py_jpeg_output_t buffer = {0};
    esp_vision_libs_status_t status;
    if (source->is_compressed) {
        esp_vision_libs_bytes_view_t input = {source->data, source->size};
        esp_vision_libs_pixel_format_t working_format = source->is_color ? ESP_VISION_LIBS_RGB565_LE : ESP_VISION_LIBS_GRAY8;
        status = esp_vision_libs_jpeg_transcode_growing(input, working_format, roi ? &area : NULL,
                                                        transform, &config, reserve_jpeg, &buffer, &output);
    } else {
        esp_vision_libs_image_view_t view = py_libs_image(source);
        status = esp_vision_libs_jpeg_encode_growing(&view, roi ? &area : NULL, transform, &config,
                                                     reserve_jpeg, &buffer, &output);
    }
    if (status != ESP_VISION_LIBS_OK) {
        if (buffer.raw) {
            m_del(uint8_t, buffer.raw, buffer.allocation);
        }
        if (buffer.exception != MP_OBJ_NULL) {
            nlr_raise(MP_OBJ_TO_PTR(buffer.exception));
        }
        if (status == ESP_VISION_LIBS_BACKEND_ERROR) {
            mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("Compression Failed!"));
        }
        py_libs_check(status);
    }
    encoded->_raw = buffer.raw;
    encoded->data = output.data;
    encoded->size = output.size_bytes;
    return buffer.allocation;
}

uint32_t py_libs_raw_phase(const image_t *source, const rectangle_t *roi,
                           const esp_vision_libs_transform_config_t *config)
{
    esp_vision_libs_image_view_t view = py_libs_image(source);
    unsigned x = roi->x + (config->mirror_x ? roi->w - 1 : 0);
    unsigned y = roi->y + (config->mirror_y ? roi->h - 1 : 0);
    if (source->is_bayer) {
        unsigned phase = (view.format - ESP_VISION_LIBS_BAYER_BGGR8) ^ (x & 1) ^ ((y & 1) << 1);
        if (config->transpose) {
            phase = ((phase & 1) << 1) | ((phase & 2) >> 1);
        }
        const uint32_t formats[] = {PIXFORMAT_BAYER_BGGR, PIXFORMAT_BAYER_GBRG, PIXFORMAT_BAYER_GRBG, PIXFORMAT_BAYER_RGGB};
        return formats[phase];
    }
    return ((view.format - ESP_VISION_LIBS_YUYV422) ^ (x & 1)) ? PIXFORMAT_YVU422 : PIXFORMAT_YUV422;
}
