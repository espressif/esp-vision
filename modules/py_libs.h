/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#include "py/mpconfig.h"
#include "py/obj.h"
#include "esp_vision_libs/image/transform.h"
#include "esp_vision_libs/image/filter.h"
#include "esp_vision_libs/image/draw.h"
#include "esp_vision_libs/image/math.h"
#include "esp_vision_libs/image/statistics.h"

struct image;
struct list;
struct rectangle;
esp_vision_libs_rect_t py_libs_roi(const struct rectangle *roi);
// Uses the caller's 32-item scratch space or a GC-owned array for longer lists.
esp_vision_libs_thresholds_t py_libs_thresholds(const struct list *list, bool invert, esp_vision_libs_threshold_t items[32], const struct image *image);
void py_libs_check(esp_vision_libs_status_t status);
esp_vision_libs_context_t py_libs_context(size_t workspace_bytes);
// Context control structures may still use internal RAM, subject to Libs' budget.
esp_vision_libs_context_t py_libs_psram_context(size_t workspace_bytes);
esp_vision_libs_context_t py_libs_mask_context(const esp_vision_libs_image_buffer_t *destination);
esp_vision_libs_context_t py_libs_draw_context(const esp_vision_libs_image_buffer_t *destination);
void py_libs_finish(esp_vision_libs_context_t context, esp_vision_libs_status_t status);
esp_vision_libs_image_view_t py_libs_image(const struct image *image);
esp_vision_libs_image_buffer_t py_libs_buffer(const struct image *image);
esp_vision_libs_image_view_t py_libs_buffer_view(const esp_vision_libs_image_buffer_t *buffer);
esp_vision_libs_color_t py_libs_color(const struct image *image, int native);
size_t py_libs_workspace(const struct image *image);
size_t py_libs_filter_workspace(esp_vision_libs_filter_workspace_kind_t kind, const struct image *image,
                                uint32_t radius, const esp_vision_libs_image_view_t *mask);

// Arguments and Python allocation must be prepared before creating the context.
// Libs returns synchronously; release native workspace before raising in Python.
#define PY_LIBS_FILTER_WITH_WORKSPACE(operation, image, config, workspace) do { \
    esp_vision_libs_image_buffer_t destination = py_libs_buffer(image); \
    esp_vision_libs_image_view_t source = py_libs_buffer_view(&destination); \
    esp_vision_libs_context_t context = py_libs_context(workspace); \
    py_libs_finish(context, operation(context, &source, NULL, config, &destination)); \
} while (0)
#define PY_LIBS_DRAW(operation, image, geometry, config) do { \
    esp_vision_libs_image_buffer_t destination = py_libs_buffer(image); \
    esp_vision_libs_context_t context = py_libs_draw_context(&destination); \
    py_libs_finish(context, operation(context, &destination, geometry, config)); \
} while (0)

esp_vision_libs_transform_config_t py_libs_transform(uint32_t hint, float x_scale, float y_scale,
                                                     int channel, int alpha, const uint16_t *palette,
                                                     const uint8_t *alpha_palette);
const struct image *py_libs_decode(const struct image *source, struct image *decoded);

void py_libs_draw_line(struct image *image, int x0, int y0, int x1, int y1, int color, int thickness);
void py_libs_draw_segments(struct image *image, const esp_vision_libs_segment_t *segments,
                           size_t count, int color, int thickness);
void py_libs_draw_circle(struct image *image, int x, int y, int radius, int color, int thickness, bool fill);
void py_libs_draw_rectangle(struct image *image, int x, int y, int w, int h, int color, int thickness, bool fill);
void py_libs_draw_ellipse(struct image *image, int x, int y, int rx, int ry, int rotation, int color, int thickness, bool fill);

void py_libs_render(struct image *destination, const struct image *source, const struct rectangle *roi,
                    const esp_vision_libs_transform_config_t *config);
mp_obj_t py_libs_jpeg_into(const struct image *source, int quality, int subsampling, mp_obj_t out);
// Return the GC allocation size for callers that release encoded->_raw.
size_t py_libs_encode(const struct image *source, struct image *encoded, const struct rectangle *roi,
                      const esp_vision_libs_transform_config_t *transform, int quality, int subsampling);
uint32_t py_libs_raw_phase(const struct image *source, const struct rectangle *roi,
                           const esp_vision_libs_transform_config_t *config);

#ifdef __cplusplus
}
#endif
