/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */

    .section .rodata
.Lweights:
    .byte 1, 2, 4

    .text

/* Accumulate [1, 2, 1] across one input row, scaled by its vertical weight. */
    .macro gaussian_row ptr, outer, center
    esp.vld.128.ip q0, \ptr, 16
    esp.vld.128.ip q1, \ptr, 16
    esp.vld.128.ip q2, \ptr, -16
    li a5, 15
    esp.movx.w.sar.bytes a5
    esp.src.q q3, q0, q1
    esp.vmulas.u8.qacc q3, \outer
    esp.vmulas.u8.qacc q1, \center
    li a5, 1
    esp.movx.w.sar.bytes a5
    esp.src.q q3, q1, q2
    esp.vmulas.u8.qacc q3, \outer
    .endm

/* a0-a2 point to the aligned vectors preceding the first center vector.
 * a3 points to the first aligned output vector. a4 is a positive block count.
 */
    .balign 4
    .global evl_pie_gaussian_gray3_blocks
    .type evl_pie_gaussian_gray3_blocks, @function
evl_pie_gaussian_gray3_blocks:
    addi sp, sp, -16
    sw s0, 0(sp)
    sw s1, 4(sp)
    esp.movx.r.cfg s0
    esp.movx.r.sar.bytes s1
    /* For nonnegative sums floor implements the legacy unsigned truncation. */
    andi a5, s0, -497
    esp.movx.w.cfg a5
    la t4, .Lweights
    esp.vldbc.8.ip q4, t4, 0
    addi t4, t4, 1
    esp.vldbc.8.ip q5, t4, 0
    addi t4, t4, 1
    esp.vldbc.8.ip q6, t4, 0
1:
    esp.zero.qacc
    gaussian_row a0, q4, q5
    gaussian_row a1, q5, q6
    gaussian_row a2, q4, q5
    li a5, 4
    esp.srcmb.u8.qacc q0, a5, 0
    esp.vst.128.ip q0, a3, 16
    addi a4, a4, -1
    bnez a4, 1b
    esp.movx.w.sar.bytes s1
    esp.movx.w.cfg s0
    lw s0, 0(sp)
    lw s1, 4(sp)
    addi sp, sp, 16
    ret
    .size evl_pie_gaussian_gray3_blocks, . - evl_pie_gaussian_gray3_blocks
