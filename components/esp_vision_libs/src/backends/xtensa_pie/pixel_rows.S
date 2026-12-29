/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */

    .section .rodata.evl_s3_pixel_masks,"a",@progbits
    .align 16
.Lthreshold_masks:
    .rept 4
    .word 0x80808080
    .endr
    .word 0x08040201, 0x80402010, 0x08040201, 0x80402010
.Lgray_rgb_masks:
    .rept 4
    .word 0x1c1c1c1c
    .endr
    .rept 4
    .word 0x1f1f1f1f
    .endr
    .rept 4
    .word 0xf8f8f8f8
    .endr
    .rept 4
    .word 0x07070707
    .endr
.Lrgb_math_masks:
    .rept 4
    .word 0x001f001f
    .endr
    .rept 4
    .word 0x07e007e0
    .endr
.Lrgb_gray_coefficients:
    .rept 4
    .word 0xf800f800
    .endr
    .rept 4
    .word 0x00210021
    .endr
    .rept 4
    .word 0x00260026
    .endr
    .rept 4
    .word 0x07e007e0
    .endr
    .rept 4
    .word 0x00410041
    .endr
    .rept 4
    .word 0x004b004b
    .endr
    .rept 4
    .word 0x001f001f
    .endr
    .rept 4
    .word 0x000f000f
    .endr

    .text
    .literal_position
    .align 4
    .global evl_s3_threshold_gray1_blocks
    .type evl_s3_threshold_gray1_blocks, @function
    /* a2=input, a3=output, a4=pixels, a5=aligned biased bounds,
     * a6=output XOR mask. A block reads all 16 bytes before it stores 2. */
evl_s3_threshold_gray1_blocks:
    entry sp, 32
    movi a8, .Lthreshold_masks
    ee.vld.128.ip q7, a8, 16
    ee.vld.128.ip q6, a8, 16
    ee.vld.128.ip q4, a5, 16
    ee.vld.128.ip q5, a5, 16
    srli a4, a4, 4
    loopgtz a4, 1f
    ee.vld.128.ip q0, a2, 16
    ee.xorq q0, q0, q7
    ee.vcmp.lt.s8 q1, q0, q4
    ee.vcmp.gt.s8 q2, q0, q5
    ee.orq q0, q1, q2
    ee.andq q0, q0, q6
    /* Three pairwise folds leave the two consecutive bitmap bytes first. */
    .rept 3
    ee.zero.q q1
    ee.vunzip.8 q0, q1
    ee.orq q0, q0, q1
    .endr
    ee.movi.32.a q0, a8, 0
    xor a8, a8, a6
    s8i a8, a3, 0
    srli a8, a8, 8
    s8i a8, a3, 1
    addi a3, a3, 2
1:
    retw
    .size evl_s3_threshold_gray1_blocks, .-evl_s3_threshold_gray1_blocks

    .align 4
    .global evl_s3_gray_rgb565_blocks
    .type evl_s3_gray_rgb565_blocks, @function
    /* a2=input, a3=output, a4=pixels. Both buffers start on 16-byte boundaries. */
evl_s3_gray_rgb565_blocks:
    entry sp, 32
    movi a8, .Lgray_rgb_masks
    ee.vld.128.ip q4, a8, 16
    ee.vld.128.ip q5, a8, 16
    ee.vld.128.ip q6, a8, 16
    ee.vld.128.ip q7, a8, 16
    movi a5, 3
    movi a6, 5
    rsr.sar a7
    srli a4, a4, 4
    loopgtz a4, 1f
    ee.vld.128.ip q0, a2, 16
    ee.andq q1, q0, q4
    wsr.sar a5
    ee.vsl.32 q1, q1
    ee.vsr.32 q2, q0
    ee.andq q2, q2, q5
    ee.orq q1, q1, q2
    wsr.sar a6
    ee.vsr.32 q2, q0
    ee.andq q2, q2, q7
    ee.andq q0, q0, q6
    ee.orq q0, q0, q2
    ee.vzip.8 q1, q0
    ee.vst.128.ip q1, a3, 16
    ee.vst.128.ip q0, a3, 16
1:
    wsr.sar a7
    retw
    .size evl_s3_gray_rgb565_blocks, .-evl_s3_gray_rgb565_blocks

    .align 4
    .global evl_s3_yuv422_gray_blocks
    .type evl_s3_yuv422_gray_blocks, @function
    /* Both YUYV and YVYU store Y in the low byte of each pixel.
     * a2 and a3 are aligned, a4 counts whole groups of 16 pixels. */
evl_s3_yuv422_gray_blocks:
    entry sp, 32
    srli a4, a4, 4
    loopgtz a4, 1f
    ee.vld.128.ip q0, a2, 16
    ee.vld.128.ip q1, a2, 16
    ee.vunzip.8 q0, q1
    ee.vst.128.ip q0, a3, 16
1:
    retw
    .size evl_s3_yuv422_gray_blocks, .-evl_s3_yuv422_gray_blocks

    .align 4
    .global evl_s3_rgb565_gray_blocks
    .type evl_s3_rgb565_gray_blocks, @function
    /* a2=input, a3=output, a4=pixels. All transfers are whole 16-byte vectors.
     * Exact bit-replication is floor(33 * c5 / 4) or floor(65 * c6 / 16).
     * Fold field extraction into the respective multiply's right shift. */
evl_s3_rgb565_gray_blocks:
    entry sp, 32
    movi a9, .Lrgb_gray_coefficients
    addi a10, a9, 16
    rsr.sar a7
    srli a4, a4, 4
    loopgtz a4, 1f
    mov a8, a9
    ee.vld.128.ip q0, a2, 16
    ee.vld.128.ip q1, a2, 16

    ee.vld.128.ip q4, a8, 16
    ee.vld.128.ip q5, a8, 16
    ee.vld.128.ip q6, a8, 16
    ee.andq q2, q0, q4
    ee.andq q3, q1, q4
    ssai 13
    ee.vmul.u16 q2, q2, q5
    ee.vmul.u16 q3, q3, q5
    ssai 0
    ee.vmul.u16 q2, q2, q6
    ee.vmul.u16 q3, q3, q6

    ee.vld.128.ip q4, a8, 16
    ee.vld.128.ip q5, a8, 16
    ee.vld.128.ip q6, a8, 16
    ee.andq q7, q1, q4
    ee.andq q4, q0, q4
    ssai 9
    ee.vmul.u16 q4, q4, q5
    ee.vmul.u16 q7, q7, q5
    ssai 0
    ee.vmul.u16 q4, q4, q6
    ee.vmul.u16 q7, q7, q6
    ee.vadds.s16 q2, q2, q4
    ee.vadds.s16 q3, q3, q7

    ee.vld.128.ip q4, a8, 16
    ee.vld.128.ip q6, a8, 16
    ee.vld.128.ip q5, a10, 0
    ee.andq q0, q0, q4
    ee.andq q1, q1, q4
    ssai 2
    ee.vmul.u16 q0, q0, q5
    ee.vmul.u16 q1, q1, q5
    ssai 0
    ee.vmul.u16 q0, q0, q6
    ee.vmul.u16 q1, q1, q6
    /* The weighted sum is at most 255 * 128 = 32640 in each signed lane. */
    ee.vadds.s16 q0, q0, q2
    ee.vadds.s16 q1, q1, q3
    ssai 7
    ee.vsr.32 q0, q0
    ee.vsr.32 q1, q1
    ee.vunzip.8 q0, q1
    ee.vst.128.ip q0, a3, 16
1:
    wsr.sar a7
    retw
    .size evl_s3_rgb565_gray_blocks, .-evl_s3_rgb565_gray_blocks

    .macro rgb_channel mode, dst, left, right, limit
    .ifc \mode,add
    ee.vadds.s16 \dst, \left, \right
    ee.vmin.s16 \dst, \dst, \limit
    .endif
    .ifc \mode,sub
    ee.vsubs.s16 \dst, \left, \right
    ee.vmax.s16 \dst, \dst, q7
    .endif
    .ifc \mode,rsub
    ee.vsubs.s16 \dst, \right, \left
    ee.vmax.s16 \dst, \dst, q7
    .endif
    .ifc \mode,min
    ee.vmin.s16 \dst, \left, \right
    .endif
    .ifc \mode,max
    ee.vmax.s16 \dst, \left, \right
    .endif
    .ifc \mode,difference
    ee.vsubs.s16 q7, \right, \left
    ee.vsubs.s16 \dst, \left, \right
    ee.vmax.s16 \dst, \dst, q7
    .endif
    .endm

    /* a2=left, a3=right, a4=output, a5=bytes. Process eight RGB565 pixels.
     * Treat red as unshifted 0..31 so comparisons and sums fit signed lanes.
     * The green and blue values can stay at their original bit positions. */
    .macro rgb565 name, mode
    .align 4
    .global \name
    .type \name, @function
\name:
    entry sp, 32
    movi a8, .Lrgb_math_masks
    ee.vld.128.ip q5, a8, 16
    ee.vld.128.ip q6, a8, 16
    ee.zero.q q7
    rsr.sar a7
    ssai 11
    srli a5, a5, 4
    loopgtz a5, 1f
    ee.vld.128.ip q0, a2, 16
    ee.vld.128.ip q1, a3, 16
    ee.vsr.32 q2, q0
    ee.vsr.32 q3, q1
    ee.andq q2, q2, q5
    ee.andq q3, q3, q5
    rgb_channel \mode, q2, q2, q3, q5
    ee.vsl.32 q2, q2
    ee.andq q3, q0, q6
    ee.andq q4, q1, q6
    rgb_channel \mode, q3, q3, q4, q6
    ee.orq q2, q2, q3
    ee.andq q0, q0, q5
    ee.andq q1, q1, q5
    rgb_channel \mode, q0, q0, q1, q5
    ee.orq q2, q2, q0
    ee.vst.128.ip q2, a4, 16
1:
    wsr.sar a7
    retw
    .size \name, .-\name
    .endm

    rgb565 evl_s3_rgb565_add, add
    rgb565 evl_s3_rgb565_sub, sub
    rgb565 evl_s3_rgb565_rsub, rsub
    rgb565 evl_s3_rgb565_min, min
    rgb565 evl_s3_rgb565_max, max
    rgb565 evl_s3_rgb565_difference, difference
