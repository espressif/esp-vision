/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
    .section .rodata.evl_s3_median_masks,"a",@progbits
    .align 16
.Lmedian_masks:
    .rept 4
    .word 0x80808080
    .endr
    .rept 4
    .word 0xfcfcfcfc
    .endr

    .text
    .literal_position

    .macro neighbors ptr, left, center, right
    ee.vld.128.ip \left, \ptr, 16
    ee.vld.128.ip \center, \ptr, 16
    ee.vld.128.ip \right, \ptr, -16
    wur.sar_byte a13
    ee.src.q \left, \left, \center
    wur.sar_byte a14
    ee.src.q \right, \center, \right
    .endm

    .macro sort_pair left, right, spare
    ee.vmin.s8 \spare, \left, \right
    ee.vmax.s8 \right, \left, \right
    ee.orq \left, \spare, \spare
    .endm

    .align 4
    .global evl_s3_gray3_median_blocks
    .type evl_s3_gray3_median_blocks, @function
    /* a2..a4 point at the vectors preceding the first output block. */
evl_s3_gray3_median_blocks:
    entry sp, 128
    beqz a6, 2f
    movi a7, .Lmedian_masks
    addi a8, sp, 32
    addi a9, sp, 48
    addi a10, sp, 64
    addi a11, sp, 80
    addi a12, sp, 96
    movi a13, 15
    movi a14, 1
    rur.sar_byte a15
1:
    ee.vld.128.ip q6, a7, 0
    neighbors a2, q0, q1, q2
    ee.xorq q0, q0, q6
    ee.xorq q1, q1, q6
    ee.xorq q2, q2, q6
    ee.vst.128.ip q1, a8, 0
    neighbors a3, q3, q4, q5
    ee.xorq q3, q3, q6
    ee.xorq q4, q4, q6
    ee.xorq q5, q5, q6
    ee.vst.128.ip q2, a12, 0
    neighbors a4, q6, q7, q1
    ee.vld.128.ip q2, a7, 0
    ee.xorq q6, q6, q2
    ee.xorq q7, q7, q2
    ee.xorq q1, q1, q2
    ee.vld.128.ip q2, a12, 0
    ee.vst.128.ip q6, a9, 0
    ee.vst.128.ip q7, a10, 0
    ee.vst.128.ip q1, a11, 0

    /* The fourth-rank selection network in gray3_fourth, biased for signed lanes. */
    sort_pair q0, q3, q6
    ee.vld.128.ip q1, a8, 0
    ee.vld.128.ip q7, a10, 0
    sort_pair q1, q7, q6
    sort_pair q2, q5, q6
    ee.vst.128.ip q1, a8, 0
    ee.vld.128.ip q6, a11, 0
    sort_pair q4, q6, q1
    sort_pair q0, q7, q1
    sort_pair q2, q4, q1
    ee.vmax.s8 q2, q0, q2
    sort_pair q3, q6, q0
    ee.vld.128.ip q0, a9, 0
    sort_pair q5, q0, q1
    ee.vmin.s8 q7, q7, q6
    ee.vld.128.ip q1, a8, 0
    sort_pair q1, q3, q6
    sort_pair q4, q5, q6
    ee.vmax.s8 q4, q1, q4
    ee.vmin.s8 q3, q3, q0
    ee.vmin.s8 q5, q5, q7
    sort_pair q2, q4, q0
    sort_pair q3, q5, q0
    ee.vmax.s8 q3, q2, q3
    ee.vmin.s8 q4, q4, q5
    ee.vmin.s8 q3, q3, q4
    ee.vld.128.ip q0, a7, 16
    ee.vld.128.ip q1, a7, -16
    ee.xorq q3, q3, q0
    ee.andq q3, q3, q1
    ee.vst.128.ip q3, a5, 16
    addi a6, a6, -1
    bnez a6, 1b
    wur.sar_byte a15
2:
    retw
    .size evl_s3_gray3_median_blocks, .-evl_s3_gray3_median_blocks
