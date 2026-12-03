/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

// This file is only compiled on ESP32-P4 (see micropython.cmake), where the
// esp_h264 component is pulled in as a private dependency of esp_video.

#include "h264.h"

#include <limits.h>
#include <stdlib.h>

#include "esp_h264_alloc.h"
#include "esp_h264_enc_single_hw.h"
#include "ev_memory.h"

struct esp_vision_h264_enc {
    esp_h264_enc_handle_t enc;
    int w;
    int h;
    uint8_t *in_buf;        // 16-byte / cache-aligned, DMA-capable packed YUV420 input
    uint32_t in_buf_size;   // actual allocation size (cache-line aligned)
    size_t raw_size;        // RGB565 source bytes per frame
    uint32_t packed_size;   // YUV420 input bytes per frame
    uint8_t *out_buf;       // encoded NAL output
    uint32_t out_buf_size;  // actual allocation size
    uint32_t pts;           // monotonically increasing presentation timestamp
};

static esp_err_t esp_vision_h264_err_to_esp_err(esp_h264_err_t err)
{
    switch (err) {
    case ESP_H264_ERR_OK:
        return ESP_OK;
    case ESP_H264_ERR_ARG:
        return ESP_ERR_INVALID_ARG;
    case ESP_H264_ERR_MEM:
        return ESP_ERR_NO_MEM;
    case ESP_H264_ERR_UNSUPPORTED:
        return ESP_ERR_NOT_SUPPORTED;
    case ESP_H264_ERR_TIMEOUT:
        return ESP_ERR_TIMEOUT;
    case ESP_H264_ERR_OVERFLOW:
        return ESP_ERR_INVALID_SIZE;
    case ESP_H264_ERR_FAIL:
    default:
        return ESP_FAIL;
    }
}

void esp_vision_h264_close(esp_vision_h264_enc_t *enc)
{
    if (enc == NULL) {
        return;
    }
    if (enc->enc != NULL) {
        esp_h264_enc_close(enc->enc);
        esp_h264_enc_del(enc->enc);
        enc->enc = NULL;
    }
    if (enc->in_buf != NULL) {
        esp_h264_free(enc->in_buf);
        enc->in_buf = NULL;
    }
    if (enc->out_buf != NULL) {
        esp_h264_free(enc->out_buf);
        enc->out_buf = NULL;
    }
    free(enc);
}

esp_err_t esp_vision_h264_open(int width, int height, int fps, int gop,
                               int bitrate, int qp_min, int qp_max,
                               esp_vision_h264_enc_t **out_enc)
{
    if (out_enc == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_enc = NULL;

    // Hardware encoder constraints: 16-aligned, 80..1920 x 80..2032.
    if ((width <= 0) || (height <= 0) || ((width % 16) != 0) || ((height % 16) != 0) ||
            (width < 80) || (width > 1920) || (height < 80) || (height > 2032)) {
        return ESP_ERR_INVALID_SIZE;
    }
    if ((fps <= 0) || (fps > 255) || (gop <= 0) || (gop > 255) || (bitrate <= 0) ||
            (qp_min < 0) || (qp_max > ESP_H264_QP_MAX) || (qp_min > qp_max)) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t raw_size = (size_t)width * (size_t)height * sizeof(uint16_t);
    if (raw_size > UINT32_MAX) {
        return ESP_ERR_INVALID_SIZE;
    }

    esp_vision_h264_enc_t *self = esp_vision_memory_calloc(1, sizeof(*self), MALLOC_CAP_8BIT);
    if (self == NULL) {
        return ESP_ERR_NO_MEM;
    }
    self->w = width;
    self->h = height;
    self->raw_size = raw_size;
    self->packed_size = (uint32_t)(raw_size / 4 * 3);

    esp_h264_enc_cfg_hw_t cfg = {
        .pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY,
        .gop = (uint8_t)gop,
        .fps = (uint8_t)fps,
        .res = {
            .width = (uint16_t)width,
            .height = (uint16_t)height,
        },
        .rc = {
            .bitrate = (uint32_t)bitrate,
            .qp_min = (uint8_t)qp_min,
            .qp_max = (uint8_t)qp_max,
        },
    };

    esp_h264_err_t h264_ret = esp_h264_enc_hw_new(&cfg, &self->enc);
    if (h264_ret != ESP_H264_ERR_OK) {
        esp_vision_h264_close(self);
        return esp_vision_h264_err_to_esp_err(h264_ret);
    }
    h264_ret = esp_h264_enc_open(self->enc);
    if (h264_ret != ESP_H264_ERR_OK) {
        esp_vision_h264_close(self);
        return esp_vision_h264_err_to_esp_err(h264_ret);
    }

    // DMA-capable, cache-aligned input; the encoder reads it over DMA.
    self->in_buf = esp_h264_aligned_calloc(16, 1, self->packed_size, &self->in_buf_size,
                                           ESP_H264_MEM_SPIRAM);
    // Output capacity: encoded frame never exceeds the raw input size.
    self->out_buf = esp_h264_aligned_calloc(16, 1, (uint32_t)raw_size, &self->out_buf_size,
                                            ESP_H264_MEM_SPIRAM);
    if ((self->in_buf == NULL) || (self->out_buf == NULL)) {
        esp_vision_h264_close(self);
        return ESP_ERR_NO_MEM;
    }

    *out_enc = self;
    return ESP_OK;
}

typedef struct {
    int r;
    int g;
    int b;
} h264_rgb_t;

static inline h264_rgb_t h264_read_rgb565(const uint8_t *source)
{
    unsigned pixel = source[0] | ((unsigned)source[1] << 8);
    unsigned r = pixel >> 11;
    unsigned g = (pixel >> 5) & 63;
    unsigned b = pixel & 31;
    return (h264_rgb_t) {
        (r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)
    };
}

static inline uint8_t h264_video_luma(h264_rgb_t pixel)
{
    return 16 + ((66 * pixel.r + 129 * pixel.g + 25 * pixel.b + 128) >> 8);
}

static void h264_pack_yuv420(uint8_t *out, const uint8_t *source, size_t width, size_t height)
{
    size_t source_stride = width * 2;
    size_t output_stride = width * 3 / 2;
    for (size_t y = 0; y < height; y += 2) {
        const uint8_t *top = source;
        const uint8_t *bottom = source + source_stride;
        uint8_t *u_row = out;
        uint8_t *v_row = out + output_stride;
        for (size_t x = 0; x < width; x += 2) {
            h264_rgb_t a = h264_read_rgb565(top);
            h264_rgb_t b = h264_read_rgb565(top + 2);
            h264_rgb_t c = h264_read_rgb565(bottom);
            h264_rgb_t d = h264_read_rgb565(bottom + 2);
            int r = a.r + b.r + c.r + d.r;
            int g = a.g + b.g + c.g + d.g;
            int blue = a.b + b.b + c.b + d.b;
            // BT.601 video range with chroma averaged over each 2x2 block.
            *u_row++ = (uint8_t)(((128 << 10) - 38 * r - 74 * g + 112 * blue + 512) >> 10);
            *u_row++ = h264_video_luma(a);
            *u_row++ = h264_video_luma(b);
            *v_row++ = (uint8_t)(((128 << 10) + 112 * r - 94 * g - 18 * blue + 512) >> 10);
            *v_row++ = h264_video_luma(c);
            *v_row++ = h264_video_luma(d);
            top += 4;
            bottom += 4;
        }
        source += source_stride * 2;
        out += output_stride * 2;
    }
}

esp_err_t esp_vision_h264_encode(esp_vision_h264_enc_t *enc, const esp_vision_libs_image_view_t *source,
                                 uint8_t **nal, size_t *nal_len, int *frame_type)
{
    if ((enc == NULL) || (nal == NULL) || (nal_len == NULL) || (source == NULL) ||
            (source->data == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (source->format != ESP_VISION_LIBS_RGB565_LE) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if ((source->width != (uint32_t)enc->w) || (source->height != (uint32_t)enc->h) ||
            (source->stride_bytes != (size_t)enc->w * sizeof(uint16_t)) ||
            (source->size_bytes < enc->raw_size)) {
        return ESP_ERR_INVALID_SIZE;
    }

    // The hardware encoder driver does the cache writeback (input) and
    // invalidate (output) around its own DMA internally, so no manual cache
    // maintenance is needed here for these (cacheable PSRAM) buffers.
    // Use the encoder's native input layout to avoid RGB565 prediction-frame
    // chroma corruption on dark frames. Write directly into the DMA buffer.
    h264_pack_yuv420(enc->in_buf, source->data, enc->w, enc->h);

    esp_h264_enc_in_frame_t in_frame = {
        .raw_data = {
            .buffer = enc->in_buf,
            .len = enc->packed_size,
        },
        .pts = enc->pts,
    };
    esp_h264_enc_out_frame_t out_frame = {
        .raw_data = {
            .buffer = enc->out_buf,
            .len = enc->out_buf_size,
        },
    };

    esp_h264_err_t h264_ret = esp_h264_enc_process(enc->enc, &in_frame, &out_frame);
    if (h264_ret != ESP_H264_ERR_OK) {
        return esp_vision_h264_err_to_esp_err(h264_ret);
    }

    enc->pts++;
    *nal = out_frame.raw_data.buffer;
    *nal_len = out_frame.length;
    if (frame_type != NULL) {
        *frame_type = (int)out_frame.frame_type;
    }
    return ESP_OK;
}
