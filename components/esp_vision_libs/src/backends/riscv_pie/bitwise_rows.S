/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */

    .text

/* a0, a1, a2 point to aligned spans. a3 is a positive multiple of 16. */
    .macro pointwise_blocks name, operation, invert=0, swap=0
    .balign 4
    .global evl_pie_\name
    .type evl_pie_\name, @function
evl_pie_\name:
1:
    esp.vld.128.ip q0, a0, 16
    esp.vld.128.ip q1, a1, 16
    .if \swap
    \operation q0, q1, q0
    .else
    \operation q0, q0, q1
    .endif
    .if \invert
    esp.notq q0, q0
    .endif
    esp.vst.128.ip q0, a2, 16
    addi a3, a3, -16
    bnez a3, 1b
    ret
    .size evl_pie_\name, . - evl_pie_\name
    .endm

    pointwise_blocks and, esp.andq
    pointwise_blocks nand, esp.andq, 1
    pointwise_blocks or, esp.orq
    pointwise_blocks nor, esp.orq, 1
    pointwise_blocks xor, esp.xorq
    pointwise_blocks xnor, esp.xorq, 1
    pointwise_blocks gray_add, esp.vadd.u8
    pointwise_blocks gray_sub, esp.vsub.u8
    pointwise_blocks gray_rsub, esp.vsub.u8, 0, 1
    pointwise_blocks gray_min, esp.vmin.u8
    pointwise_blocks gray_max, esp.vmax.u8

    .balign 4
    .global evl_pie_gray_difference
    .type evl_pie_gray_difference, @function
evl_pie_gray_difference:
1:
    esp.vld.128.ip q0, a0, 16
    esp.vld.128.ip q1, a1, 16
    esp.vsub.u8 q2, q0, q1
    esp.vsub.u8 q0, q1, q0
    esp.orq q0, q0, q2
    esp.vst.128.ip q0, a2, 16
    addi a3, a3, -16
    bnez a3, 1b
    ret
    .size evl_pie_gray_difference, . - evl_pie_gray_difference
