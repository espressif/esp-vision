/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/image/types.h
 * @brief Image configuration and value types.
 * @details Types are always declared; their presence does not enable operations. Configurations
 *     have no implicit Python defaults. All nested pointers are borrowed for the synchronous call.
 *     Angles explicitly named degrees use degrees; rotation_radians uses radians. Threshold lists
 *     borrow caller-owned predicates; only blobs limit their count to 32 code bits. Grayscale
 *     unused channels are zero. Color/alpha palettes have exactly 256 entries when supplied. See
 *     the component C API guide for threshold domains and transform restrictions.
 */
#ifndef ESP_VISION_LIBS_IMAGE_TYPES_H
#define ESP_VISION_LIBS_IMAGE_TYPES_H

#include "esp_vision_libs_context.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ESP_VISION_LIBS_ASPECT_EXPLICIT = 0,
    ESP_VISION_LIBS_ASPECT_KEEP = 1,
    ESP_VISION_LIBS_ASPECT_EXPAND = 2,
    ESP_VISION_LIBS_ASPECT_IGNORE = 3
} esp_vision_libs_aspect_t;

typedef enum {
    ESP_VISION_LIBS_EDGE_SIMPLE = 0,
    ESP_VISION_LIBS_EDGE_CANNY = 1
} esp_vision_libs_edge_method_t;

typedef enum {
    ESP_VISION_LIBS_CHANNEL_BINARY = 0,
    ESP_VISION_LIBS_CHANNEL_GRAY = 1,
    ESP_VISION_LIBS_CHANNEL_LAB = 2
} esp_vision_libs_channels_t;

typedef enum {
    ESP_VISION_LIBS_OPERAND_IMAGE = 0,
    ESP_VISION_LIBS_OPERAND_COLOR = 1
} esp_vision_libs_operand_kind_t;

typedef enum {
    ESP_VISION_LIBS_COLOR_BINARY = 0,
    ESP_VISION_LIBS_COLOR_GRAY = 1,
    ESP_VISION_LIBS_COLOR_RGB = 2,
    ESP_VISION_LIBS_COLOR_LAB = 3,
    ESP_VISION_LIBS_COLOR_YUV = 4
} esp_vision_libs_color_space_t;

typedef struct {
    esp_vision_libs_color_space_t space;
    int32_t channels[3];
} esp_vision_libs_color_value_t;

typedef struct {
    uint32_t native_value;
    esp_vision_libs_color_t rgb;
    bool rgb_valid;
} esp_vision_libs_pixel_t;

/* Every pointer in the following operation configurations is call-borrowed. */
/* Threshold endpoints normally form an ordered interval in the pixel format's
 * domain. The sole exception low={1,0,0}, high={0,0,0} is an empty predicate.
 * Each item is matched then XORed with thresholds.invert; empty predicates
 * retain their list position/code bit. A zero count remains an empty list. */
typedef struct {
    int16_t low[3], high[3];
} esp_vision_libs_threshold_t;

typedef struct {
    /** Borrowed ordered predicates, including duplicates and empty slots. */
    const esp_vision_libs_threshold_t *items;
    size_t count;
    bool invert;
} esp_vision_libs_thresholds_t;

typedef struct {
    const esp_vision_libs_image_view_t *mask;
    bool threshold, invert;
    int32_t offset;
    uint32_t radius;
} esp_vision_libs_filter_config_t;

typedef struct {
    esp_vision_libs_filter_config_t common;
    float percentile;
} esp_vision_libs_median_config_t;

typedef struct {
    esp_vision_libs_filter_config_t common;
    float bias;
} esp_vision_libs_midpoint_config_t;

typedef struct {
    esp_vision_libs_filter_config_t common;
    const int32_t *kernel;
    size_t kernel_count;
    float multiplier, add;
} esp_vision_libs_convolve_config_t;

typedef struct {
    esp_vision_libs_filter_config_t common;
    bool unsharp;
    float multiplier, add;
} esp_vision_libs_gaussian_config_t;

typedef struct {
    esp_vision_libs_filter_config_t common;
    bool sharpen;
    float multiplier, add;
} esp_vision_libs_laplacian_config_t;

typedef struct {
    esp_vision_libs_filter_config_t common;
    float color_sigma, space_sigma;
} esp_vision_libs_bilateral_config_t;

typedef struct {
    esp_vision_libs_thresholds_t thresholds;
    bool zero;
    const esp_vision_libs_image_view_t *mask;
} esp_vision_libs_binary_config_t;

typedef struct {
    const esp_vision_libs_image_view_t *mask;
} esp_vision_libs_mask_config_t;

typedef struct {
    uint32_t radius, threshold;
    const esp_vision_libs_image_view_t *mask;
} esp_vision_libs_morphology_config_t;

typedef struct {
    bool adaptive;
    float clip_limit;
    const esp_vision_libs_image_view_t *mask;
} esp_vision_libs_histeq_config_t;

typedef struct {
    esp_vision_libs_operand_kind_t kind;
    const esp_vision_libs_image_view_t *image;
    esp_vision_libs_color_t color;
} esp_vision_libs_operand_t;

typedef struct {
    float x_scale, y_scale;
    esp_vision_libs_interpolation_t interpolation;
    bool mirror_x, mirror_y, transpose, center, black_background;
    bool extract_channel_first, apply_palette_first;
    esp_vision_libs_aspect_t aspect;
    int32_t rgb_channel;
    uint8_t alpha;
    const uint16_t *color_palette;
    size_t color_palette_count;
    const uint8_t *alpha_palette;
    size_t alpha_palette_count;
    const esp_vision_libs_image_view_t *mask;
} esp_vision_libs_transform_config_t;

typedef struct {
    int32_t x, y;
    const esp_vision_libs_rect_t *source_roi;
    esp_vision_libs_transform_config_t transform;
} esp_vision_libs_math_config_t;

typedef struct {
    esp_vision_libs_interpolation_t interpolation;
} esp_vision_libs_resize_config_t;

typedef struct {
    /* Borrowed immutable table: exactly 256 aligned RGB565 values. */
    const uint16_t *palette;
    size_t palette_count;
} esp_vision_libs_colorize_config_t;

typedef struct {
    esp_vision_libs_color_t color;
    uint32_t thickness;
    bool fill;
} esp_vision_libs_draw_config_t;

typedef struct {
    esp_vision_libs_color_t color;
    float scale;
    int32_t x_spacing, y_spacing;
    bool mono_space;
    int32_t char_rotation, string_rotation;
    bool char_hmirror, char_vflip, string_hmirror, string_vflip;
} esp_vision_libs_text_config_t;

typedef struct {
    int32_t x, y;
    float angle_degrees;
} esp_vision_libs_draw_keypoint_t;

typedef struct {
    esp_vision_libs_draw_config_t style;
    uint32_t size;
} esp_vision_libs_marker_config_t;

typedef struct {
    esp_vision_libs_thresholds_t thresholds;
    size_t bin_count[3];
    const esp_vision_libs_image_view_t *difference;
} esp_vision_libs_histogram_config_t;

typedef struct {
    esp_vision_libs_channels_t channels;
    size_t bin_count[3];
    const float *bins[3];
} esp_vision_libs_histogram_view_t;

typedef struct {
    esp_vision_libs_channels_t channels;
    size_t bin_count[3];
    esp_vision_libs_float_buffer_t bins[3];
} esp_vision_libs_histogram_buffer_t;

typedef struct {
    int32_t mean, median, mode, stdev, min, max, lower_quartile, upper_quartile;
} esp_vision_libs_channel_statistics_t;

typedef struct {
    esp_vision_libs_channels_t channels;
    esp_vision_libs_channel_statistics_t values[3];
} esp_vision_libs_statistics_t;

typedef struct {
    esp_vision_libs_channels_t channels;
    int32_t values[3];
} esp_vision_libs_channel_values_t;

typedef struct {
    esp_vision_libs_thresholds_t thresholds;
    uint32_t x_stride, y_stride;
    uint32_t area_threshold, pixels_threshold;
    bool robust;
} esp_vision_libs_regression_config_t;

typedef struct {
    bool valid;
    esp_vision_libs_line_t line;
} esp_vision_libs_regression_result_t;

typedef struct {
    esp_vision_libs_edge_method_t method;
    int32_t low_threshold, high_threshold;
} esp_vision_libs_edges_config_t;

#ifdef __cplusplus
}
#endif
#endif /* ESP_VISION_LIBS_IMAGE_TYPES_H */
