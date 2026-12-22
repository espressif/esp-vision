/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */

#include "evl_yuv422.h"

    .section .rodata.evl_pie_color, "a", @progbits
    .balign 2
.Lgray_rgb:
    .half 3, 2, 2048, 32
.Lrgb_gray:
    .half 11, 31, 3, 2, 38
    .half 5, 63, 2, 4, 75
    .half 31, 3, 2, 15
    .half 7
.Lyuv_rgb:
    .half 255, 8
    .half 179, 7, 511, 179, 3, 2048
    .half 91, 44, 7, 511, 135, 2, 32
    .half 227, 7, 511, 227, 3

/* a0 and a1 are 16-byte aligned. a2 is a positive multiple of 16 pixels. */
    .macro conversion name
    .section .text.evl_pie_\name, "ax", @progbits
    .balign 4
    .global evl_pie_\name
    .type evl_pie_\name, @function
evl_pie_\name:
    .endm

/* Right shifts use floor, and products are initially unshifted. */
    .macro color_enter
    addi sp, sp, -16
    sw s0, 0(sp)
    sw s1, 4(sp)
    esp.movx.r.cfg s0
    esp.movx.r.sar s1
    andi a5, s0, -497
    esp.movx.w.cfg a5
    li a5, 0
    esp.movx.w.sar a5
    .endm

    .macro color_leave
    esp.movx.w.sar s1
    esp.movx.w.cfg s0
    lw s0, 0(sp)
    lw s1, 4(sp)
    addi sp, sp, 16
    .endm

    .macro constant dest
    esp.vldbc.16.ip \dest, a3, 2
    .endm

    .macro gray_pack gray
    esp.vsrd.16 q2, \gray, q4
    esp.vsrd.16 q3, \gray, q5
    esp.vmul.u16 \gray, q2, q6
    esp.vmul.u16 q3, q3, q7
    esp.orq \gray, \gray, q3
    esp.orq \gray, \gray, q2
    esp.vst.128.ip \gray, a1, 16
    .endm

    conversion gray8_to_rgb565_blocks
    color_enter
    la a3, .Lgray_rgb
    constant q4
    constant q5
    constant q6
    constant q7
1:
    esp.vldext.u8.ip q0, q1, a0, 16
    gray_pack q0
    gray_pack q1
    addi a2, a2, -16
    bnez a2, 1b
    color_leave
    ret
    .size evl_pie_gray8_to_rgb565_blocks, . - evl_pie_gray8_to_rgb565_blocks

/* Read a field, replicate 5 or 6 bits to 8, and apply its coefficient.
 * Blue is already the low field. q2 is the weighted result. */
    .macro weighted_channel pixel, shift=1
    .if \shift
    constant q4
    esp.vsrd.16 q2, \pixel, q4
    constant q4
    esp.andq q2, q2, q4
    .else
    constant q4
    esp.andq q2, \pixel, q4
    .endif
    constant q4
    esp.vsld.16 q3, q2, q4
    constant q4
    esp.vsrd.16 q2, q2, q4
    esp.orq q2, q3, q2
    constant q4
    esp.vmul.u16 q2, q2, q4
    .endm

    .macro rgb_luma pixel
    mv a3, a4
    weighted_channel \pixel
    esp.orq q5, q2, q2
    weighted_channel \pixel
    esp.vadd.u16 q5, q5, q2
    weighted_channel \pixel, 0
    esp.vadd.u16 q5, q5, q2
    constant q4
    esp.vsrd.16 \pixel, q5, q4
    .endm

    conversion rgb565_to_gray8_blocks
    color_enter
    la a4, .Lrgb_gray
1:
    esp.vld.128.ip q0, a0, 16
    esp.vld.128.ip q1, a0, 16
    rgb_luma q0
    rgb_luma q1
    esp.vunzip.8 q0, q1
    esp.vst.128.ip q0, a1, 16
    addi a2, a2, -16
    bnez a2, 1b
    color_leave
    ret
    .size evl_pie_rgb565_to_gray8_blocks, . - evl_pie_rgb565_to_gray8_blocks

/* Y is in the even byte for both YUYV and YVYU, including odd ROIs. */
    conversion yuv422_to_gray8_blocks
1:
    esp.vld.128.ip q0, a0, 16
    esp.vld.128.ip q1, a0, 16
    esp.vunzip.8 q0, q1
    esp.vst.128.ip q0, a1, 16
    addi a2, a2, -16
    bnez a2, 1b
    ret
    .size evl_pie_yuv422_to_gray8_blocks, . - evl_pie_yuv422_to_gray8_blocks

/* Each macro handles a vector of eight pixels, starting at an even source
 * pixel. q0 is luma and q1/q2 hold duplicated chroma for each pixel pair.
 * Unsigned chroma products retain the exact biased coefficients:
 * floor(k*(c-128)/128) == floor(k*c/128)-k.
 * The same rule applies to the sum of both green products. */
    .macro yuv_load
    esp.vld.128.ip q0, a0, 16
    mv a3, a4
    constant q4
    esp.vsrd.16 q1, q0, q4
    esp.andq q1, q1, q7
    esp.andq q0, q0, q7
    esp.orq q2, q1, q1
    esp.vunzip.16 q1, q2
    esp.orq q3, q1, q1
    esp.vzip.16 q1, q3
    esp.orq q3, q2, q2
    esp.vzip.16 q2, q3
    .endm

/* Mask the signed-shift extension of the unsigned 16-bit product. */
    .macro yuv_chroma_floor
    constant q4
    esp.vsrd.16 q3, q3, q4
    constant q4
    esp.andq q3, q3, q4
    .endm

    .macro yuv_clamp_quantize
    esp.zero.q q4
    esp.vmax.s16 q3, q3, q4
    esp.vmin.s16 q3, q3, q7
    constant q4
    esp.vsrd.16 q3, q3, q4
    .endm

    .macro yuv_pack uv, vu
    yuv_load
    constant q4
    esp.vmul.u16 q3, \uv, q4
    yuv_chroma_floor
    esp.vadd.u16 q3, q3, q0
    constant q4
    esp.vsub.s16 q3, q3, q4
    yuv_clamp_quantize
    constant q4
    esp.vmul.u16 q5, q3, q4

    constant q4
    esp.vmul.u16 q3, \uv, q4
    constant q4
    esp.vmul.u16 q6, \vu, q4
    esp.vadd.u16 q3, q3, q6
    yuv_chroma_floor
    constant q4
    esp.vadd.u16 q4, q0, q4
    esp.vsub.s16 q3, q4, q3
    yuv_clamp_quantize
    constant q4
    esp.vmul.u16 q3, q3, q4
    esp.orq q5, q5, q3

    constant q4
    esp.vmul.u16 q3, \vu, q4
    yuv_chroma_floor
    esp.vadd.u16 q3, q3, q0
    constant q4
    esp.vsub.s16 q3, q3, q4
    yuv_clamp_quantize
    esp.orq q5, q5, q3
    esp.vst.128.ip q5, a1, 16
    .endm

    .macro yuv_conversion name, uv, vu
    conversion \name
    color_enter
    la a3, .Lyuv_rgb
    constant q7
    mv a4, a3
1:
    yuv_pack \uv, \vu
    yuv_pack \uv, \vu
    addi a2, a2, -16
    bnez a2, 1b
    color_leave
    ret
    .size evl_pie_\name, . - evl_pie_\name
    .endm

/* The multiply sequence consumes Cr first, Cb second. */
#if EVL_YUV422_CB_FIRST(1)
    yuv_conversion yuyv422_to_rgb565_blocks, q2, q1
    yuv_conversion yvyu422_to_rgb565_blocks, q1, q2
#else
    yuv_conversion yuyv422_to_rgb565_blocks, q1, q2
    yuv_conversion yvyu422_to_rgb565_blocks, q2, q1
#endif
