/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */

    .section .rodata
    .balign 2
.Larea_constants:
    .half 0x00ff, -8, 2, -2

    .text
    .balign 4
    .global evl_pie_gray_area_half
    .type evl_pie_gray_area_half, @function

    /* Reduce the next eight pairs into halfword lanes. */
    .macro reduce_pairs result
    esp.vld.128.ip q2, a0, 16
    esp.vld.128.ip q3, a1, 16
    esp.andq \result, q2, q4
    esp.andq q5, q3, q4
    esp.vadd.u16 \result, \result, q5
    esp.vsld.16 q2, q2, q6
    esp.vsld.16 q3, q3, q6
    /* Keep only the extracted bytes after each signed lane shift. */
    esp.andq q2, q2, q4
    esp.andq q3, q3, q4
    esp.vadd.u16 q2, q2, q3
    esp.vadd.u16 \result, \result, q2
    esp.vadd.u16 \result, \result, q7
    .endm

/* a0/a1 point to two aligned source rows. a2 is a separate aligned
 * destination. a3 is a positive output count divisible by 16.
 */
evl_pie_gray_area_half:
    la a4, .Larea_constants
    esp.vldbc.16.ip q4, a4, 2
    esp.vldbc.16.ip q6, a4, 2
    esp.vldbc.16.ip q7, a4, 2
1:
    reduce_pairs q0
    reduce_pairs q1
    esp.vldbc.16.ip q5, a4, 0
    esp.vsld.16 q0, q0, q5
    esp.vsld.16 q1, q1, q5
    esp.vunzip.8 q0, q1
    esp.vst.128.ip q0, a2, 16
    addi a3, a3, -16
    bnez a3, 1b
    ret
    .size evl_pie_gray_area_half, . - evl_pie_gray_area_half
