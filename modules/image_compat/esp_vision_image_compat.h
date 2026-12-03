/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright (C) 2013-2024 OpenMV, LLC.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

/*
 * OpenMV Python compatibility header, adapted from imlib.h. It retains
 * firmware image storage, pixel access and value types used by the bindings.
 * This header is outside the public Libs API and its distribution. Libs and
 * Runtime must include their own contracts.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <math.h>
#include <float.h>
#include "collections.h"
#define IMLIB_PI                 3.14159265358979323846f

#define IM_LOG2_2(x)             (((x) & 0x2ULL) ? (2) :             1)                                // NO ({ ... }) !
#define IM_LOG2_4(x)             (((x) & 0xCULL) ? (2 + IM_LOG2_2((x) >> 2)) :  IM_LOG2_2(x))          // NO ({ ... }) !
#define IM_LOG2_8(x)             (((x) & 0xF0ULL) ? (4 + IM_LOG2_4((x) >> 4)) :  IM_LOG2_4(x))         // NO ({ ... }) !
#define IM_LOG2_16(x)            (((x) & 0xFF00ULL) ? (8 + IM_LOG2_8((x) >> 8)) :  IM_LOG2_8(x))       // NO ({ ... }) !
#define IM_LOG2_32(x)            (((x) & 0xFFFF0000ULL) ? (16 + IM_LOG2_16((x) >> 16)) : IM_LOG2_16(x)) // NO ({ ... }) !
#define IM_LOG2(x)               (((x) & 0xFFFFFFFF00000000ULL) ? (32 + IM_LOG2_32((x) >> 32)) : IM_LOG2_32(x)) // NO ({ ... }) !

#define IM_IS_SIGNED(a)          (__builtin_types_compatible_p(__typeof__(a), signed) || \
                                  __builtin_types_compatible_p(__typeof__(a), signed long))
#define IM_IS_UNSIGNED(a)        (__builtin_types_compatible_p(__typeof__(a), unsigned) || \
                                  __builtin_types_compatible_p(__typeof__(a), unsigned long))
#define IM_SIGN_COMPARE(a, b)    ((IM_IS_SIGNED(a) && IM_IS_UNSIGNED(b)) || \
                                  (IM_IS_SIGNED(b) && IM_IS_UNSIGNED(a)))

#define IM_MAX(a, b)                                    \
    ({__typeof__ (a) _a = (a); __typeof__ (b) _b = (b); \
      __builtin_choose_expr(IM_SIGN_COMPARE(_a, _b), (void) 0, (_a > _b ? _a : _b)); })

#define IM_MIN(a, b)                                    \
    ({__typeof__ (a) _a = (a); __typeof__ (b) _b = (b); \
      __builtin_choose_expr(IM_SIGN_COMPARE(_a, _b), (void) 0, (_a < _b ? _a : _b)); })

#define IM_CLAMP(x, min, max)    IM_MAX(IM_MIN((x), (max)), (min))

#define IM_DIV(a, b)             ({ __typeof__ (a) _a = (a); __typeof__ (b) _b = (b); _b ? (_a / _b) : 0; })
#define IM_MOD(a, b)             ({ __typeof__ (a) _a = (a); __typeof__ (b) _b = (b); _b ? (_a % _b) : 0; })

#define INT8_T_BITS              (sizeof(int8_t) * 8)
#define INT8_T_MASK              (INT8_T_BITS - 1)
#define INT8_T_SHIFT             IM_LOG2(INT8_T_MASK)

#define INT16_T_BITS             (sizeof(int16_t) * 8)
#define INT16_T_MASK             (INT16_T_BITS - 1)
#define INT16_T_SHIFT            IM_LOG2(INT16_T_MASK)

#define INT32_T_BITS             (sizeof(int32_t) * 8)
#define INT32_T_MASK             (INT32_T_BITS - 1)
#define INT32_T_SHIFT            IM_LOG2(INT32_T_MASK)

#define INT64_T_BITS             (sizeof(int64_t) * 8)
#define INT64_T_MASK             (INT64_T_BITS - 1)
#define INT64_T_SHIFT            IM_LOG2(INT64_T_MASK)

#define UINT8_T_BITS             (sizeof(uint8_t) * 8)
#define UINT8_T_MASK             (UINT8_T_BITS - 1)
#define UINT8_T_SHIFT            IM_LOG2(UINT8_T_MASK)

#define UINT16_T_BITS            (sizeof(uint16_t) * 8)
#define UINT16_T_MASK            (UINT16_T_BITS - 1)
#define UINT16_T_SHIFT           IM_LOG2(UINT16_T_MASK)

#define UINT32_T_BITS            (sizeof(uint32_t) * 8)
#define UINT32_T_MASK            (UINT32_T_BITS - 1)
#define UINT32_T_SHIFT           IM_LOG2(UINT32_T_MASK)

#define UINT64_T_BITS            (sizeof(uint64_t) * 8)
#define UINT64_T_MASK            (UINT64_T_BITS - 1)
#define UINT64_T_SHIFT           IM_LOG2(UINT64_T_MASK)

#define IM_DEG2RAD(x)            (((x) * IMLIB_PI) / 180.0f)
#define IM_RAD2DEG(x)            (((x) * 180.0f) / IMLIB_PI)

typedef struct point {
    int16_t x;
    int16_t y;
} point_t;
typedef struct line {
    int16_t x1;
    int16_t y1;
    int16_t x2;
    int16_t y2;
} line_t;
typedef struct rectangle {
    int16_t x;
    int16_t y;
    int16_t w;
    int16_t h;
} rectangle_t;
typedef struct color_thresholds_list_lnk_data {
    uint8_t LMin, LMax; // or grayscale
    int8_t AMin, AMax;
    int8_t BMin, BMax;
}color_thresholds_list_lnk_data_t;
typedef struct histogram {
    int LBinCount;
    float *LBins;
    int ABinCount;
    float *ABins;
    int BBinCount;
    float *BBins;
} histogram_t;
typedef struct percentile {
    uint8_t LValue;
    int8_t AValue;
    int8_t BValue;
} percentile_t;
typedef struct threshold {
    uint8_t LValue;
    int8_t AValue;
    int8_t BValue;
} threshold_t;
typedef struct statistics {
    uint8_t LMean, LMedian, LMode, LSTDev, LMin, LMax, LLQ, LUQ;
    int8_t AMean, AMedian, AMode, ASTDev, AMin, AMax, ALQ, AUQ;
    int8_t BMean, BMedian, BMode, BSTDev, BMin, BMax, BLQ, BUQ;
} statistics_t;
typedef struct find_lines_list_lnk_data {
    line_t line;
    uint32_t magnitude;
    int16_t theta, rho;
} find_lines_list_lnk_data_t;
#define COLOR_BINARY_MIN                        0
#define COLOR_BINARY_MAX                        1
#define COLOR_GRAYSCALE_BINARY_MIN              0x00
#define COLOR_GRAYSCALE_BINARY_MAX              0xFF
#define COLOR_RGB565_BINARY_MIN                 0x0000
#define COLOR_RGB565_BINARY_MAX                 0xFFFF

#define COLOR_GRAYSCALE_MIN                     0
#define COLOR_GRAYSCALE_MAX                     255

#define COLOR_R5_MIN                            0
#define COLOR_R5_MAX                            31
#define COLOR_G6_MIN                            0
#define COLOR_G6_MAX                            63
#define COLOR_B5_MIN                            0
#define COLOR_B5_MAX                            31

#define COLOR_R8_MIN                            0
#define COLOR_R8_MAX                            255
#define COLOR_G8_MIN                            0
#define COLOR_G8_MAX                            255
#define COLOR_B8_MIN                            0
#define COLOR_B8_MAX                            255

#define COLOR_L_MIN                             0
#define COLOR_L_MAX                             100
#define COLOR_A_MIN                             -128
#define COLOR_A_MAX                             127
#define COLOR_B_MIN                             -128
#define COLOR_B_MAX                             127

#define COLOR_Y_MIN                             0
#define COLOR_Y_MAX                             255
#define COLOR_U_MIN                             -128
#define COLOR_U_MAX                             127
#define COLOR_V_MIN                             -128
#define COLOR_V_MAX                             127

// RGB565 Stuff //

#define COLOR_RGB565_TO_R5(pixel)               (((pixel) >> 11) & 0x1F)
#define COLOR_RGB565_TO_R8(pixel)             \
    ({                                        \
        __typeof__ (pixel) __pixel = (pixel); \
        __pixel = (__pixel >> 8) & 0xF8;      \
        __pixel | (__pixel >> 5);             \
    })

#define COLOR_RGB565_TO_G6(pixel)               (((pixel) >> 5) & 0x3F)
#define COLOR_RGB565_TO_G8(pixel)             \
    ({                                        \
        __typeof__ (pixel) __pixel = (pixel); \
        __pixel = (__pixel >> 3) & 0xFC;      \
        __pixel | (__pixel >> 6);             \
    })

#define COLOR_RGB565_TO_B5(pixel)               ((pixel) & 0x1F)
#define COLOR_RGB565_TO_B8(pixel)             \
    ({                                        \
        __typeof__ (pixel) __pixel = (pixel); \
        __pixel = (__pixel << 3) & 0xF8;      \
        __pixel | (__pixel >> 5);             \
    })

#define COLOR_R5_G6_B5_TO_RGB565(r5, g6, b5)    (((r5) << 11) | ((g6) << 5) | (b5))
#define COLOR_R8_G8_B8_TO_RGB565(r8, g8, b8)    ((((r8) & 0xF8) << 8) | (((g8) & 0xFC) << 3) | ((b8) >> 3))

#define COLOR_RGB888_TO_Y(r8, g8, b8)           ((((r8) * 38) + ((g8) * 75) + ((b8) * 15)) >> 7) // 0.299R + 0.587G + 0.114B
#define COLOR_RGB565_TO_Y(rgb565)                \
    ({                                           \
        __typeof__ (rgb565) __rgb565 = (rgb565); \
        int r = COLOR_RGB565_TO_R8(__rgb565);    \
        int g = COLOR_RGB565_TO_G8(__rgb565);    \
        int b = COLOR_RGB565_TO_B8(__rgb565);    \
        COLOR_RGB888_TO_Y(r, g, b);              \
    })

#define COLOR_Y_TO_RGB888(pixel)                ((pixel) * 0x010101)
#define COLOR_Y_TO_RGB565(pixel)                          \
    ({                                                    \
        __typeof__ (pixel) __pixel = (pixel);             \
        int __rb_pixel = (__pixel >> 3) & 0x1F;           \
        (__rb_pixel * 0x0801) + ((__pixel << 3) & 0x7E0); \
    })

#define COLOR_RGB888_TO_U(r8, g8, b8)           ((((r8) * -21) - ((g8) * 43) + ((b8) * 64)) >> 7) // -0.168736R - 0.331264G + 0.5B
#define COLOR_RGB565_TO_U(rgb565)                \
    ({                                           \
        __typeof__ (rgb565) __rgb565 = (rgb565); \
        int r = COLOR_RGB565_TO_R8(__rgb565);    \
        int g = COLOR_RGB565_TO_G8(__rgb565);    \
        int b = COLOR_RGB565_TO_B8(__rgb565);    \
        COLOR_RGB888_TO_U(r, g, b);              \
    })

#define COLOR_RGB888_TO_V(r8, g8, b8)           ((((r8) * 64) - ((g8) * 54) - ((b8) * 10)) >> 7) // 0.5R - 0.418688G - 0.081312B
#define COLOR_RGB565_TO_V(rgb565)                \
    ({                                           \
        __typeof__ (rgb565) __rgb565 = (rgb565); \
        int r = COLOR_RGB565_TO_R8(__rgb565);    \
        int g = COLOR_RGB565_TO_G8(__rgb565);    \
        int b = COLOR_RGB565_TO_B8(__rgb565);    \
        COLOR_RGB888_TO_V(r, g, b);              \
    })

#define COLOR_BINARY_TO_GRAYSCALE(pixel)        ((pixel) * COLOR_GRAYSCALE_MAX)
#define COLOR_RGB565_TO_BINARY(pixel)           (COLOR_RGB565_TO_Y(pixel) > (((COLOR_Y_MAX - COLOR_Y_MIN) / 2) + COLOR_Y_MIN))
#define COLOR_RGB565_TO_GRAYSCALE(pixel)        COLOR_RGB565_TO_Y(pixel)
#define COLOR_GRAYSCALE_TO_BINARY(pixel)        (((int) (pixel)) > \
                                                 (((COLOR_GRAYSCALE_MAX - COLOR_GRAYSCALE_MIN) / 2) + COLOR_GRAYSCALE_MIN))

typedef enum {
    COLOR_PALETTE_RAINBOW,
    COLOR_PALETTE_IRONBOW,
    COLOR_PALETTE_DEPTH,
    COLOR_PALETTE_EVT_DARK,
    COLOR_PALETTE_EVT_LIGHT
} color_palette_t;
// Pixel format IDs.
typedef enum {
    PIXFORMAT_ID_BINARY = 1,
    PIXFORMAT_ID_GRAY   = 2,
    PIXFORMAT_ID_RGB565 = 3,
    PIXFORMAT_ID_BAYER  = 4,
    PIXFORMAT_ID_YUV422 = 5,
    PIXFORMAT_ID_JPEG   = 6,
    PIXFORMAT_ID_PNG    = 7,
    PIXFORMAT_ID_ARGB8  = 8,
    /* Note: Update PIXFORMAT_IS_VALID when adding new formats */
} pixformat_id_t;

// Pixel sub-format IDs.
// YUV422 matches the YUV pattern of YUYV...
// YVU422 matches the YUV pattern of YVYU...
//
// BGGR matches the bayer pattern of BGBG...
//                                   GRGR...
// GBRG matches the bayer pattern of GBGB...
//                                   RGRG...
// GRBG matches the bayer pattern of GRGR...
//                                   BGBG...
// RGGB matches the bayer pattern of RGRG...
// Note: The bayer sub-format must not overflow csi.cfa_format.
typedef enum {
    SUBFORMAT_ID_GRAY8  = 0,
    SUBFORMAT_ID_GRAY16 = 1,
    SUBFORMAT_ID_BGGR   = 0,
    SUBFORMAT_ID_GBRG   = 1,
    SUBFORMAT_ID_GRBG   = 2,
    SUBFORMAT_ID_RGGB   = 3,
    SUBFORMAT_ID_YUV422 = 0,
    SUBFORMAT_ID_YVU422 = 1,
    /* Note: Update PIXFORMAT_IS_VALID when adding new formats */
} subformat_id_t;

// Pixel format Byte Per Pixel.
typedef enum {
    PIXFORMAT_BPP_BINARY = 0,
    PIXFORMAT_BPP_GRAY8  = 1,
    PIXFORMAT_BPP_GRAY16 = 2,
    PIXFORMAT_BPP_RGB565 = 2,
    PIXFORMAT_BPP_BAYER  = 1,
    PIXFORMAT_BPP_YUV422 = 2,
    PIXFORMAT_BPP_ARGB8  = 4,
    /* Note: Update PIXFORMAT_IS_VALID when adding new formats */
} pixformat_bpp_t;

// Pixel format flags.
#define PIXFORMAT_FLAGS_Y          (1 << 28) // YUV format.
#define PIXFORMAT_FLAGS_M          (1 << 27) // Mutable format.
#define PIXFORMAT_FLAGS_C          (1 << 26) // Colored format.
#define PIXFORMAT_FLAGS_J          (1 << 25) // Compressed format (JPEG/PNG).
#define PIXFORMAT_FLAGS_R          (1 << 24) // RAW/Bayer format.
#define PIXFORMAT_FLAGS_CY         (PIXFORMAT_FLAGS_C | PIXFORMAT_FLAGS_Y)
#define PIXFORMAT_FLAGS_CM         (PIXFORMAT_FLAGS_C | PIXFORMAT_FLAGS_M)
#define PIXFORMAT_FLAGS_CR         (PIXFORMAT_FLAGS_C | PIXFORMAT_FLAGS_R)
#define PIXFORMAT_FLAGS_CJ         (PIXFORMAT_FLAGS_C | PIXFORMAT_FLAGS_J)
#define IMLIB_IMAGE_MAX_SIZE(x)    ((x) & 0xFFFFFFFF)

// *INDENT-OFF*
// Each pixel format encodes flags, pixel format id and bpp as follows:
// 31......29  28  27  26  25  24  23..........16  15...........8  7.............0
// <RESERVED>  YF  MF  CF  JF  RF  <PIXFORMAT_ID>  <SUBFORMAT_ID>  <BYTES_PER_PIX>
// NOTE: Bit 31-30 must Not be used for pixformat_t to be used as mp_int_t.
typedef enum {
  PIXFORMAT_INVALID    = (0x00000000U),
  PIXFORMAT_BINARY     = (PIXFORMAT_FLAGS_M  | (PIXFORMAT_ID_BINARY << 16) | (0                   << 8) | PIXFORMAT_BPP_BINARY ),
  PIXFORMAT_GRAYSCALE  = (PIXFORMAT_FLAGS_M  | (PIXFORMAT_ID_GRAY   << 16) | (SUBFORMAT_ID_GRAY8  << 8) | PIXFORMAT_BPP_GRAY8  ),
  PIXFORMAT_RGB565     = (PIXFORMAT_FLAGS_CM | (PIXFORMAT_ID_RGB565 << 16) | (0                   << 8) | PIXFORMAT_BPP_RGB565 ),
  PIXFORMAT_ARGB8      = (PIXFORMAT_FLAGS_CM | (PIXFORMAT_ID_ARGB8  << 16) | (0                   << 8) | PIXFORMAT_BPP_ARGB8  ),
  PIXFORMAT_BAYER      = (PIXFORMAT_FLAGS_CR | (PIXFORMAT_ID_BAYER  << 16) | (SUBFORMAT_ID_BGGR   << 8) | PIXFORMAT_BPP_BAYER  ),
  PIXFORMAT_BAYER_BGGR = (PIXFORMAT_FLAGS_CR | (PIXFORMAT_ID_BAYER  << 16) | (SUBFORMAT_ID_BGGR   << 8) | PIXFORMAT_BPP_BAYER  ),
  PIXFORMAT_BAYER_GBRG = (PIXFORMAT_FLAGS_CR | (PIXFORMAT_ID_BAYER  << 16) | (SUBFORMAT_ID_GBRG   << 8) | PIXFORMAT_BPP_BAYER  ),
  PIXFORMAT_BAYER_GRBG = (PIXFORMAT_FLAGS_CR | (PIXFORMAT_ID_BAYER  << 16) | (SUBFORMAT_ID_GRBG   << 8) | PIXFORMAT_BPP_BAYER  ),
  PIXFORMAT_BAYER_RGGB = (PIXFORMAT_FLAGS_CR | (PIXFORMAT_ID_BAYER  << 16) | (SUBFORMAT_ID_RGGB   << 8) | PIXFORMAT_BPP_BAYER  ),
  PIXFORMAT_YUV        = (PIXFORMAT_FLAGS_CY | (PIXFORMAT_ID_YUV422 << 16) | (SUBFORMAT_ID_YUV422 << 8) | PIXFORMAT_BPP_YUV422 ),
  PIXFORMAT_YUV422     = (PIXFORMAT_FLAGS_CY | (PIXFORMAT_ID_YUV422 << 16) | (SUBFORMAT_ID_YUV422 << 8) | PIXFORMAT_BPP_YUV422 ),
  PIXFORMAT_YVU422     = (PIXFORMAT_FLAGS_CY | (PIXFORMAT_ID_YUV422 << 16) | (SUBFORMAT_ID_YVU422 << 8) | PIXFORMAT_BPP_YUV422 ),
  PIXFORMAT_JPEG       = (PIXFORMAT_FLAGS_CJ | (PIXFORMAT_ID_JPEG   << 16) | (0                   << 8) | 0                    ),
  PIXFORMAT_PNG        = (PIXFORMAT_FLAGS_CJ | (PIXFORMAT_ID_PNG    << 16) | (0                   << 8) | 0                    ),
  PIXFORMAT_LAST       = (0xFFFFFFFFU),
} pixformat_t;
// *INDENT-ON*

#define PIXFORMAT_MUTABLE_ANY \
        PIXFORMAT_BINARY:     \
    case PIXFORMAT_GRAYSCALE: \
    case PIXFORMAT_RGB565:    \
    case PIXFORMAT_ARGB8      \

#define PIXFORMAT_BAYER_ANY    \
    PIXFORMAT_BAYER_BGGR:      \
    case PIXFORMAT_BAYER_GBRG: \
    case PIXFORMAT_BAYER_GRBG: \
    case PIXFORMAT_BAYER_RGGB  \

#define PIXFORMAT_YUV_ANY \
    PIXFORMAT_YUV422:     \
    case PIXFORMAT_YVU422 \

#define PIXFORMAT_COMPRESSED_ANY \
    PIXFORMAT_JPEG:              \
    case PIXFORMAT_PNG           \

#define IMLIB_PIXFORMAT_IS_VALID(x) \
    ((x == PIXFORMAT_BINARY)        \
     || (x == PIXFORMAT_GRAYSCALE)  \
     || (x == PIXFORMAT_RGB565)     \
     || (x == PIXFORMAT_ARGB8)      \
     || (x == PIXFORMAT_BAYER_BGGR) \
     || (x == PIXFORMAT_BAYER_GBRG) \
     || (x == PIXFORMAT_BAYER_GRBG) \
     || (x == PIXFORMAT_BAYER_RGGB) \
     || (x == PIXFORMAT_YUV422)     \
     || (x == PIXFORMAT_YVU422)     \
     || (x == PIXFORMAT_JPEG)       \
     || (x == PIXFORMAT_PNG))       \

// *INDENT-OFF*
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define PIXFORMAT_STRUCT            \
struct {                            \
  union {                           \
    struct {                        \
        uint32_t bpp            :8; \
        uint32_t subfmt_id      :8; \
        uint32_t pixfmt_id      :8; \
        uint32_t is_bayer       :1; \
        uint32_t is_compressed  :1; \
        uint32_t is_color       :1; \
        uint32_t is_mutable     :1; \
        uint32_t is_yuv         :1; \
        uint32_t /*reserved*/   :3; \
    };                              \
    uint32_t pixfmt;                \
  };                                \
  uint32_t size; /* for compressed images */ \
}
#elif defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#define PIXFORMAT_STRUCT            \
struct {                            \
  union {                           \
    struct {                        \
        uint32_t /*reserved*/   :3; \
        uint32_t is_yuv         :1; \
        uint32_t is_mutable     :1; \
        uint32_t is_color       :1; \
        uint32_t is_compressed  :1; \
        uint32_t is_bayer       :1; \
        uint32_t pixfmt_id      :8; \
        uint32_t subfmt_id      :8; \
        uint32_t bpp            :8; \
    };                              \
    uint32_t pixfmt;                \
  };                                \
  uint32_t size; /* for compressed images */ \
}
#else
#error "Byte order is not defined."
#endif
// *INDENT-ON*

typedef struct image {
    int32_t w;
    int32_t h;
    PIXFORMAT_STRUCT;
    // Keeps a reference to the GC block when used with image_alloc/image_alloc0.
    uint8_t *_raw;
    union {
        uint8_t *pixels;
        uint8_t *data;
    };
} image_t;

void image_alloc(image_t *img, size_t size);
void image_alloc0(image_t *img, size_t size);
size_t image_alloc_conversion(image_t *img, size_t size);
size_t image_line_size(image_t *ptr);
size_t image_size(image_t *ptr);

#define IMAGE_BINARY_LINE_LEN(image)             (((image)->w + UINT32_T_MASK) >> UINT32_T_SHIFT)
#define IMAGE_BINARY_LINE_LEN_BYTES(image)       (IMAGE_BINARY_LINE_LEN(image) * sizeof(uint32_t))

#define IMAGE_GRAYSCALE_LINE_LEN(image)          ((image)->w)
#define IMAGE_GRAYSCALE_LINE_LEN_BYTES(image)    (IMAGE_GRAYSCALE_LINE_LEN(image) * sizeof(uint8_t))

#define IMAGE_RGB565_LINE_LEN(image)             ((image)->w)
#define IMAGE_RGB565_LINE_LEN_BYTES(image)       (IMAGE_RGB565_LINE_LEN(image) * sizeof(uint16_t))

#define IMAGE_GET_BINARY_PIXEL(image, x, y)                                                                              \
    ({                                                                                                                   \
        __typeof__ (image) _image = (image);                                                                             \
        __typeof__ (x) _x = (x);                                                                                         \
        __typeof__ (y) _y = (y);                                                                                         \
        (((uint32_t *) _image->data)[(((_image->w + UINT32_T_MASK) >> UINT32_T_SHIFT) * _y) + (_x >> UINT32_T_SHIFT)] >> \
         (_x & UINT32_T_MASK)) & 1;                                                                                      \
    })

#define IMAGE_PUT_BINARY_PIXEL(image, x, y, v)                                                                 \
    ({                                                                                                         \
        __typeof__ (image) _image = (image);                                                                   \
        __typeof__ (x) _x = (x);                                                                               \
        __typeof__ (y) _y = (y);                                                                               \
        __typeof__ (v) _v = (v);                                                                               \
        size_t _i = (((_image->w + UINT32_T_MASK) >> UINT32_T_SHIFT) * _y) + (_x >> UINT32_T_SHIFT);           \
        size_t _j = _x & UINT32_T_MASK;                                                                        \
        ((uint32_t *) _image->data)[_i] = (((uint32_t *) _image->data)[_i] & (~(1 << _j))) | ((_v & 1) << _j); \
    })

#define IMAGE_CLEAR_BINARY_PIXEL(image, x, y)                                                                          \
    ({                                                                                                                 \
        __typeof__ (image) _image = (image);                                                                           \
        __typeof__ (x) _x = (x);                                                                                       \
        __typeof__ (y) _y = (y);                                                                                       \
        ((uint32_t *) _image->data)[(((_image->w + UINT32_T_MASK) >>                                                   \
                                      UINT32_T_SHIFT) * _y) + (_x >> UINT32_T_SHIFT)] &= ~(1 << (_x & UINT32_T_MASK)); \
    })

#define IMAGE_SET_BINARY_PIXEL(image, x, y)                                                                                              \
    ({                                                                                                                                   \
        __typeof__ (image) _image = (image);                                                                                             \
        __typeof__ (x) _x = (x);                                                                                                         \
        __typeof__ (y) _y = (y);                                                                                                         \
        ((uint32_t *) _image->data)[(((_image->w + UINT32_T_MASK) >> UINT32_T_SHIFT) * _y) + (_x >> UINT32_T_SHIFT)] |= 1 <<             \
                                                                                                                        (_x &            \
                                                                                                                         UINT32_T_MASK); \
    })

#define IMAGE_GET_GRAYSCALE_PIXEL(image, x, y)             \
    ({                                                     \
        __typeof__ (image) _image = (image);               \
        __typeof__ (x) _x = (x);                           \
        __typeof__ (y) _y = (y);                           \
        ((uint8_t *) _image->data)[(_image->w * _y) + _x]; \
    })

#define IMAGE_PUT_GRAYSCALE_PIXEL(image, x, y, v)               \
    ({                                                          \
        __typeof__ (image) _image = (image);                    \
        __typeof__ (x) _x = (x);                                \
        __typeof__ (y) _y = (y);                                \
        __typeof__ (v) _v = (v);                                \
        ((uint8_t *) _image->data)[(_image->w * _y) + _x] = _v; \
    })

#define IMAGE_GET_RGB565_PIXEL(image, x, y)                 \
    ({                                                      \
        __typeof__ (image) _image = (image);                \
        __typeof__ (x) _x = (x);                            \
        __typeof__ (y) _y = (y);                            \
        ((uint16_t *) _image->data)[(_image->w * _y) + _x]; \
    })

#define IMAGE_PUT_RGB565_PIXEL(image, x, y, v)                   \
    ({                                                           \
        __typeof__ (image) _image = (image);                     \
        __typeof__ (x) _x = (x);                                 \
        __typeof__ (y) _y = (y);                                 \
        __typeof__ (v) _v = (v);                                 \
        ((uint16_t *) _image->data)[(_image->w * _y) + _x] = _v; \
    })

#define IMAGE_GET_YUV_PIXEL(image, x, y)                    \
    ({                                                      \
        __typeof__ (image) _image = (image);                \
        __typeof__ (x) _x = (x);                            \
        __typeof__ (y) _y = (y);                            \
        ((uint16_t *) _image->data)[(_image->w * _y) + _x]; \
    })

#define IMAGE_PUT_YUV_PIXEL(image, x, y, v)                      \
    ({                                                           \
        __typeof__ (image) _image = (image);                     \
        __typeof__ (x) _x = (x);                                 \
        __typeof__ (y) _y = (y);                                 \
        __typeof__ (v) _v = (v);                                 \
        ((uint16_t *) _image->data)[(_image->w * _y) + _x] = _v; \
    })

#define IMAGE_GET_BAYER_PIXEL(image, x, y)                 \
    ({                                                     \
        __typeof__ (image) _image = (image);               \
        __typeof__ (x) _x = (x);                           \
        __typeof__ (y) _y = (y);                           \
        ((uint8_t *) _image->data)[(_image->w * _y) + _x]; \
    })

#define IMAGE_PUT_BAYER_PIXEL(image, x, y, v)                   \
    ({                                                          \
        __typeof__ (image) _image = (image);                    \
        __typeof__ (x) _x = (x);                                \
        __typeof__ (y) _y = (y);                                \
        __typeof__ (v) _v = (v);                                \
        ((uint8_t *) _image->data)[(_image->w * _y) + _x] = _v; \
    })

// Fast Stuff //

#define IMAGE_COMPUTE_BINARY_PIXEL_ROW_PTR(image, y)                                          \
    ({                                                                                        \
        __typeof__ (image) _image = (image);                                                  \
        __typeof__ (y) _y = (y);                                                              \
        ((uint32_t *) _image->data) + (((_image->w + UINT32_T_MASK) >> UINT32_T_SHIFT) * _y); \
    })

#define IMAGE_GET_BINARY_PIXEL_FAST(row_ptr, x)                       \
    ({                                                                \
        __typeof__ (row_ptr) _row_ptr = (row_ptr);                    \
        __typeof__ (x) _x = (x);                                      \
        (_row_ptr[_x >> UINT32_T_SHIFT] >> (_x & UINT32_T_MASK)) & 1; \
    })

#define IMAGE_PUT_BINARY_PIXEL_FAST(row_ptr, x, v)                       \
    ({                                                                   \
        __typeof__ (row_ptr) _row_ptr = (row_ptr);                       \
        __typeof__ (x) _x = (x);                                         \
        __typeof__ (v) _v = (v);                                         \
        size_t _i = _x >> UINT32_T_SHIFT;                                \
        size_t _j = _x & UINT32_T_MASK;                                  \
        _row_ptr[_i] = (_row_ptr[_i] & (~(1 << _j))) | ((_v & 1) << _j); \
    })

#define IMAGE_CLEAR_BINARY_PIXEL_FAST(row_ptr, x)                       \
    ({                                                                  \
        __typeof__ (row_ptr) _row_ptr = (row_ptr);                      \
        __typeof__ (x) _x = (x);                                        \
        _row_ptr[_x >> UINT32_T_SHIFT] &= ~(1 << (_x & UINT32_T_MASK)); \
    })

#define IMAGE_SET_BINARY_PIXEL_FAST(row_ptr, x)                      \
    ({                                                               \
        __typeof__ (row_ptr) _row_ptr = (row_ptr);                   \
        __typeof__ (x) _x = (x);                                     \
        _row_ptr[_x >> UINT32_T_SHIFT] |= 1 << (_x & UINT32_T_MASK); \
    })

#define IMAGE_COMPUTE_GRAYSCALE_PIXEL_ROW_PTR(image, y) \
    ({                                                  \
        __typeof__ (image) _image = (image);            \
        __typeof__ (y) _y = (y);                        \
        ((uint8_t *) _image->data) + (_image->w * _y);  \
    })

#define IMAGE_GET_GRAYSCALE_PIXEL_FAST(row_ptr, x) \
    ({                                             \
        __typeof__ (row_ptr) _row_ptr = (row_ptr); \
        __typeof__ (x) _x = (x);                   \
        _row_ptr[_x];                              \
    })

#define IMAGE_PUT_GRAYSCALE_PIXEL_FAST(row_ptr, x, v) \
    ({                                                \
        __typeof__ (row_ptr) _row_ptr = (row_ptr);    \
        __typeof__ (x) _x = (x);                      \
        __typeof__ (v) _v = (v);                      \
        _row_ptr[_x] = _v;                            \
    })

#define IMAGE_COMPUTE_RGB565_PIXEL_ROW_PTR(image, y)    \
    ({                                                  \
        __typeof__ (image) _image = (image);            \
        __typeof__ (y) _y = (y);                        \
        ((uint16_t *) _image->data) + (_image->w * _y); \
    })

#define IMAGE_GET_RGB565_PIXEL_FAST(row_ptr, x)    \
    ({                                             \
        __typeof__ (row_ptr) _row_ptr = (row_ptr); \
        __typeof__ (x) _x = (x);                   \
        _row_ptr[_x];                              \
    })

#define IMAGE_PUT_RGB565_PIXEL_FAST(row_ptr, x, v) \
    ({                                             \
        __typeof__ (row_ptr) _row_ptr = (row_ptr); \
        __typeof__ (x) _x = (x);                   \
        __typeof__ (v) _v = (v);                   \
        _row_ptr[_x] = _v;                         \
    })

#define IMAGE_COMPUTE_BAYER_PIXEL_ROW_PTR(image, y)    \
    ({                                                 \
        __typeof__ (image) _image = (image);           \
        __typeof__ (y) _y = (y);                       \
        ((uint8_t *) _image->data) + (_image->w * _y); \
    })

#define IMAGE_COMPUTE_YUV_PIXEL_ROW_PTR(image, y)       \
    ({                                                  \
        __typeof__ (image) _image = (image);            \
        __typeof__ (y) _y = (y);                        \
        ((uint16_t *) _image->data) + (_image->w * _y); \
    })

////////////////
// JPEG Stuff //
////////////////

#define JPEG_MCU_W                 (8)
#define JPEG_MCU_H                 (8)
#define JPEG_444_GS_MCU_SIZE       ((JPEG_MCU_W) *(JPEG_MCU_H))
#define JPEG_444_YCBCR_MCU_SIZE    ((JPEG_444_GS_MCU_SIZE) * 3)
#define JPEG_422_YCBCR_MCU_SIZE    ((JPEG_444_GS_MCU_SIZE) * 4)
#define JPEG_420_YCBCR_MCU_SIZE    ((JPEG_444_GS_MCU_SIZE) * 6)
#define JPEG_MAX_ALLOC_SIZE        (1024UL * 1024UL) // 1 MB

typedef enum jpeg_subsampling {
    JPEG_SUBSAMPLING_AUTO = 0,
    JPEG_SUBSAMPLING_444  = 0x11, // Chroma subsampling 4:4:4 (No subsampling)
    JPEG_SUBSAMPLING_422  = 0x21, // Chroma subsampling 4:2:2
    JPEG_SUBSAMPLING_420  = 0x22, // Chroma subsampling 4:2:0
} jpeg_subsampling_t;
// Grayscale maxes
#define IM_MAX_GS            (255)

#define IM_IS_BINARY(img)    ((img)->pixfmt == PIXFORMAT_BINARY)
#define IM_IS_GS(img)        ((img)->pixfmt == PIXFORMAT_GRAYSCALE)
#define IM_IS_RGB565(img)    ((img)->pixfmt == PIXFORMAT_RGB565)
#define IM_IS_BAYER(img)     ((img)->is_bayer)
#define IM_IS_JPEG(img)      ((img)->pixfmt == PIXFORMAT_JPEG)

#define IM_X_INSIDE(img, x)           \
    ({ __typeof__ (img) _img = (img); \
       __typeof__ (x) _x = (x);       \
       (0 <= _x) && (_x < _img->w); })

#define IM_Y_INSIDE(img, y)           \
    ({ __typeof__ (img) _img = (img); \
       __typeof__ (y) _y = (y);       \
       (0 <= _y) && (_y < _img->h); })

#define IM_GET_GS_PIXEL(img, x, y)    \
    ({ __typeof__ (img) _img = (img); \
       __typeof__ (x) _x = (x);       \
       __typeof__ (y) _y = (y);       \
       ((uint8_t *) _img->pixels)[(_y * _img->w) + _x]; })

#define IM_GET_RGB565_PIXEL(img, x, y) \
    ({ __typeof__ (img) _img = (img);  \
       __typeof__ (x) _x = (x);        \
       __typeof__ (y) _y = (y);        \
       ((uint16_t *) _img->pixels)[(_y * _img->w) + _x]; })

#define IM_SET_GS_PIXEL(img, x, y, p) \
    ({ __typeof__ (img) _img = (img); \
       __typeof__ (x) _x = (x);       \
       __typeof__ (y) _y = (y);       \
       __typeof__ (p) _p = (p);       \
       ((uint8_t *) _img->pixels)[(_y * _img->w) + _x] = _p; })

#define IM_SET_RGB565_PIXEL(img, x, y, p) \
    ({ __typeof__ (img) _img = (img);     \
       __typeof__ (x) _x = (x);           \
       __typeof__ (y) _y = (y);           \
       __typeof__ (p) _p = (p);           \
       ((uint16_t *) _img->pixels)[(_y * _img->w) + _x] = _p; })

typedef enum image_hint {
    IMAGE_HINT_AREA      = (1 << 0),
    IMAGE_HINT_BILINEAR  = (1 << 1),
    IMAGE_HINT_BICUBIC   = (1 << 2),
    IMAGE_HINT_HMIRROR   = (1 << 4),
    IMAGE_HINT_VFLIP     = (1 << 5),
    IMAGE_HINT_TRANSPOSE = (1 << 6),
    IMAGE_HINT_CENTER    = (1 << 7),
    IMAGE_HINT_EXTRACT_RGB_CHANNEL_FIRST = (1 << 8),
    IMAGE_HINT_APPLY_COLOR_PALETTE_FIRST = (1 << 9),
    IMAGE_HINT_SCALE_ASPECT_KEEP         = (1 << 10),
    IMAGE_HINT_SCALE_ASPECT_EXPAND       = (1 << 11),
    IMAGE_HINT_SCALE_ASPECT_IGNORE       = (1 << 12),
    IMAGE_HINT_BLACK_BACKGROUND = (1 << 31)
} image_hint_t;


static inline float fast_sqrtf(float value) { return sqrtf(value); }
static inline int fast_floorf(float value) { return (int)floorf(value); }
static inline int fast_ceilf(float value) { return (int)ceilf(value); }
static inline int fast_roundf(float value) { return (int)roundf(value); }
static inline float fast_fabsf(float value) { return fabsf(value); }
