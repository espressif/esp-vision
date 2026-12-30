/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_IMAGE_BACKEND_H
#define EVL_IMAGE_BACKEND_H
#include "evl_image.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A backend implements these functions directly. The build selects the implementation.
 * Only Libs types cross this interface.
 */
void evl_image_backend_read_rgb(const esp_vision_libs_image_view_t *, uint32_t x, uint32_t y, float rgb[3]);
void evl_image_backend_rgb565_lab(uint16_t pixel, int lab[3]);
void evl_image_backend_color_convert(const esp_vision_libs_color_value_t *, esp_vision_libs_color_space_t, esp_vision_libs_color_value_t *);

typedef enum {
    FILTER_BINARY,
    FILTER_HISTEQ,
    FILTER_MEAN,
    FILTER_MEDIAN,
    FILTER_MODE,
    FILTER_MIDPOINT,
    FILTER_CONVOLVE,
    FILTER_GAUSSIAN,
    FILTER_LAPLACIAN,
    FILTER_BILATERAL,
    FILTER_ERODE,
    FILTER_DILATE,
    FILTER_OPEN,
    FILTER_CLOSE,
    FILTER_TOP_HAT,
    FILTER_BLACK_HAT,
    FILTER_EDGES
} filter_op_t;
#if ESP_VISION_LIBS_HAS_IMAGE
esp_vision_libs_status_t evl_imlib_filter_workspace(
    esp_vision_libs_filter_workspace_kind_t, const esp_vision_libs_image_view_t *,
    uint32_t radius, size_t kernel_area, const esp_vision_libs_image_view_t *, size_t *);
#endif

esp_vision_libs_status_t evl_image_backend_filter_run(esp_vision_libs_context_t, filter_op_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_rect_t *, const void *, size_t, esp_vision_libs_image_buffer_t *);

esp_vision_libs_status_t evl_image_gray3_filter_run(esp_vision_libs_context_t, filter_op_t, const esp_vision_libs_image_view_t *,
                                                    const esp_vision_libs_rect_t *, const void *, size_t, esp_vision_libs_image_buffer_t *);
typedef struct {
    size_t begin, end;
} evl_pie_gray3_span_t;
/* Return the active half-open span written by PIE. A zero end means C must
 * compute the whole row. The output row must not alias any input row. */
evl_pie_gray3_span_t evl_pie_gray3_row(
    filter_op_t op, int cutoff, const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
    uint8_t *output, size_t width, size_t begin, size_t end);
evl_pie_gray3_span_t evl_s3_gray3_row(
    filter_op_t op, int cutoff, const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
    uint8_t *output, size_t width, size_t begin, size_t end);
evl_pie_gray3_span_t evl_pie_rgb565_morph_row(
    filter_op_t op, int cutoff, const uint8_t *top, const uint8_t *center, const uint8_t *bottom,
    uint8_t *output, size_t width, size_t begin, size_t end);
/* Internal callers validate that both views, when provided, are compatible GRAY8. */
void evl_image_gray8_counts(const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi,
                            const esp_vision_libs_image_view_t *difference, uint32_t counts[256]);

typedef enum {
    MATH_AND,
    MATH_NAND,
    MATH_OR,
    MATH_NOR,
    MATH_XOR,
    MATH_XNOR,
    MATH_ADD,
    MATH_SUB,
    MATH_RSUB,
    MATH_MIN,
    MATH_MAX,
    MATH_DIFFERENCE,
    MATH_DRAW
} math_op_t;
typedef void evl_pointwise_blocks_fn(const uint8_t *left, const uint8_t *right, uint8_t *out, size_t bytes);
/* The caller validates dimensions, capacity, overlap and the op first. Each
 * block invocation receives aligned pointers and a positive multiple of 16. */
bool evl_image_pointwise_aligned(math_op_t op, const esp_vision_libs_image_view_t *source,
                                 const esp_vision_libs_image_view_t *other,
                                 esp_vision_libs_image_buffer_t *destination,
                                 evl_pointwise_blocks_fn *run_blocks);
bool evl_pie_pointwise(math_op_t op, const esp_vision_libs_image_view_t *source,
                       const esp_vision_libs_image_view_t *other,
                       esp_vision_libs_image_buffer_t *destination);
bool evl_pie_task_allowed(void);
#if defined(ESP_VISION_LIBS_RISCV_PIE_COPY)
void evl_pie_copy_row(const uint8_t *src, uint8_t *dst, size_t bytes);

static inline bool evl_pie_copy_allowed(const void *src, const void *dst, size_t src_stride,
                                        size_t dst_stride, size_t bytes)
{
    // A shifted source needs two scalar edge vectors and an aligned destination.
    return bytes >= 128 && !((uintptr_t)src & 1U) &&
           !(((uintptr_t)dst | src_stride | dst_stride | bytes) & 15U) &&
           evl_pie_task_allowed();
}
#endif
bool evl_xtensa_pie_task_allowed(void);
/* Aligned buffers and a positive multiple of 16 bytes. Exact in-place is allowed. */
void evl_xtensa_pie_invert_blocks(const uint8_t *in, uint8_t *out, size_t bytes);
bool evl_xtensa_pie_bitwise(math_op_t op, const esp_vision_libs_image_view_t *source,
                            const esp_vision_libs_image_view_t *other,
                            esp_vision_libs_image_buffer_t *destination);
/* Aligned GRAY8 spans, exact in-place or separate, a positive multiple of 16 pixels. */
void evl_pie_threshold_gray8(const uint8_t *source, uint8_t *out, size_t pixels,
                             unsigned low, unsigned high, bool invert);
/* Aligned source, positive multiple of 16 pixels, and two byte stores per block. */
void evl_pie_threshold_blocks(const uint8_t *source, uint8_t *out, size_t pixels,
                              unsigned low, unsigned high, bool invert);
/* Aligned source and bounds, positive multiple of 16 pixels. The two
 * bounds each contain 16 copies of an endpoint with its sign bit flipped. */
void evl_s3_threshold_gray1_blocks(const uint8_t *source, uint8_t *out, size_t pixels,
                                   const uint32_t bounds[8], unsigned flip);
/* Aligned disjoint packed source/destination and positive multiple of 16 pixels. */
void evl_s3_gray_rgb565_blocks(const uint8_t *source, uint8_t *out, uint32_t pixels);
void evl_s3_rgb565_gray_blocks(const uint8_t *source, uint8_t *out, uint32_t pixels);
void evl_s3_yuv422_gray_blocks(const uint8_t *source, uint8_t *out, uint32_t pixels);
bool evl_pie_gaussian_gray3(const esp_vision_libs_image_view_t *source, uint8_t *scratch,
                            esp_vision_libs_image_buffer_t *destination);
/* Portable backend for the validated pointwise operand layout. */
void evl_image_pointwise_c(math_op_t op, const esp_vision_libs_image_view_t *source,
                           const esp_vision_libs_image_view_t *other, bool broadcast,
                           esp_vision_libs_image_buffer_t *destination);
esp_vision_libs_status_t evl_image_pointwise_math(
    esp_vision_libs_context_t context, math_op_t op, const esp_vision_libs_image_view_t *source, const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config, esp_vision_libs_image_buffer_t *destination);
esp_vision_libs_status_t evl_image_pointwise_binary(
    esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_binary_config_t *config,
    esp_vision_libs_image_buffer_t *destination);
/* Draw a validated and clipped eligible unit-scale composite directly. */
/* After geometry validation. A query (render=false) never touches pixels. */
bool evl_image_draw_indexed(const esp_vision_libs_operand_t *operand, const esp_vision_libs_math_config_t *config,
                            esp_vision_libs_image_buffer_t *dst, bool render);
esp_vision_libs_status_t evl_image_draw_composite(
    esp_vision_libs_context_t context, const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config, esp_vision_libs_image_buffer_t *destination,
    uint32_t width, uint32_t height);
esp_vision_libs_status_t evl_image_backend_draw_image_workspace(
    const esp_vision_libs_image_view_t *source, const esp_vision_libs_operand_t *operand,
    const esp_vision_libs_math_config_t *config, esp_vision_libs_image_buffer_t *destination,
    size_t *workspace_bytes);
esp_vision_libs_status_t evl_image_backend_math_run(esp_vision_libs_context_t, math_op_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_operand_t *, const esp_vision_libs_math_config_t *, esp_vision_libs_image_buffer_t *);

typedef enum {
    DRAW_DRAW_CLEAR,
    DRAW_DRAW_LINE,
    DRAW_DRAW_RECTANGLE,
    DRAW_DRAW_CIRCLE,
    DRAW_DRAW_ELLIPSE,
    DRAW_DRAW_TEXT,
    DRAW_DRAW_CROSS,
    DRAW_DRAW_ARROW,
    DRAW_DRAW_POLYLINE,
    DRAW_DRAW_KEYPOINTS,
    DRAW_IMAGE_MASK_RECTANGLE,
    DRAW_IMAGE_MASK_CIRCLE,
    DRAW_IMAGE_MASK_ELLIPSE
} draw_op_t;

typedef struct {
    draw_op_t op;
    esp_vision_libs_image_buffer_t *image;
    const void *config, *geometry;
    size_t geometry_bytes, count;
    esp_vision_libs_point_t position;
    esp_vision_libs_color_t color;
    esp_vision_libs_bytes_view_t text;
} draw_request_t;
esp_vision_libs_status_t evl_image_backend_draw_run(esp_vision_libs_context_t, draw_request_t *, size_t);
esp_vision_libs_status_t evl_image_backend_rectangle_workspace(const esp_vision_libs_image_buffer_t *, size_t *);
esp_vision_libs_status_t evl_image_backend_mask_workspace(const esp_vision_libs_image_buffer_t *, size_t *);

typedef enum {
    TRANSFORM_RESIZE,
    TRANSFORM_CONVERT,
    TRANSFORM_COLORIZE,
    TRANSFORM_TRANSFORM
} transform_op_t;
esp_vision_libs_status_t evl_image_backend_transform_run(esp_vision_libs_context_t, transform_op_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_rect_t *, const void *, esp_vision_libs_image_buffer_t *);

esp_vision_libs_status_t evl_imlib_histogram_workspace(
    const esp_vision_libs_image_view_t *, const esp_vision_libs_histogram_config_t *, size_t *);
esp_vision_libs_status_t evl_image_backend_statistics_run(esp_vision_libs_context_t, const esp_vision_libs_image_view_t *, const esp_vision_libs_rect_t *, const esp_vision_libs_histogram_config_t *, esp_vision_libs_histogram_buffer_t *, esp_vision_libs_statistics_t *);
esp_vision_libs_status_t evl_image_backend_histogram_values(const esp_vision_libs_histogram_view_t *, float, bool, esp_vision_libs_channel_values_t *);
esp_vision_libs_status_t evl_image_backend_histogram_statistics(const esp_vision_libs_histogram_view_t *, esp_vision_libs_statistics_t *);
esp_vision_libs_status_t evl_image_backend_regression_run(
    esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_regression_config_t *config,
    esp_vision_libs_regression_result_t *out);

#ifdef __cplusplus
}
#endif
#endif /* EVL_IMAGE_BACKEND_H */
