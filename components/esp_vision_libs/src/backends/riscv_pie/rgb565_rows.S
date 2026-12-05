/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */

    .section .rodata.evl_rgb565_masks, "a", @progbits
    .balign 16
.Lrgb565_masks:
    .rept 8
    .half 0xf800
    .endr
    .rept 8
    .half 0x07e0
    .endr
    .rept 8
    .half 0x001f
    .endr

    .text

/* Each lane holds a single masked channel. Keeping the original bit position
 * avoids shifts, and saturation never carries into another channel. */
    .macro channel operation, result, mask, clip=0, swap=0
    esp.andq q5, q0, \mask
    esp.andq q6, q1, \mask
    .if \swap
    \operation \result, q6, q5
    .else
    \operation \result, q5, q6
    .endif
    .if \clip
    esp.vmin.u16 \result, \result, \mask
    .endif
    .endm

/* a0, a1 and a2 point to aligned spans. a3 is a positive multiple of 16. */
    .macro rgb565_blocks name, operation, clip=0, swap=0
    .section .text.evl_pie_rgb565_\name, "ax", @progbits
    .balign 4
    .global evl_pie_rgb565_\name
    .type evl_pie_rgb565_\name, @function
evl_pie_rgb565_\name:
    la a4, .Lrgb565_masks
    esp.vld.128.ip q2, a4, 16
    esp.vld.128.ip q3, a4, 16
    esp.vld.128.ip q4, a4, 0
1:
    esp.vld.128.ip q0, a0, 16
    esp.vld.128.ip q1, a1, 16
    channel \operation, q7, q2, \clip, \swap
    channel \operation, q5, q3, \clip, \swap
    esp.orq q7, q7, q5
    channel \operation, q5, q4, \clip, \swap
    esp.orq q7, q7, q5
    esp.vst.128.ip q7, a2, 16
    addi a3, a3, -16
    bnez a3, 1b
    ret
    .size evl_pie_rgb565_\name, . - evl_pie_rgb565_\name
    .endm

    rgb565_blocks add, esp.vadd.u16, 1
    rgb565_blocks sub, esp.vsub.u16
    rgb565_blocks rsub, esp.vsub.u16, 0, 1
    rgb565_blocks min, esp.vmin.u16
    rgb565_blocks max, esp.vmax.u16

    .section .text.evl_pie_rgb565_difference, "ax", @progbits
    .balign 4
    .global evl_pie_rgb565_difference
    .type evl_pie_rgb565_difference, @function
evl_pie_rgb565_difference:
    la a4, .Lrgb565_masks
    esp.vld.128.ip q2, a4, 16
    esp.vld.128.ip q3, a4, 16
    esp.vld.128.ip q4, a4, 0
    addi a4, a4, -32
1:
    esp.vld.128.ip q0, a0, 16
    esp.vld.128.ip q1, a1, 16
    channel esp.vsub.u16, q7, q2
    esp.vsub.u16 q5, q6, q5
    esp.orq q7, q7, q5
    channel esp.vsub.u16, q2, q3
    esp.vsub.u16 q5, q6, q5
    esp.orq q7, q7, q2
    esp.orq q7, q7, q5
    channel esp.vsub.u16, q2, q4
    esp.vsub.u16 q5, q6, q5
    esp.orq q7, q7, q2
    esp.orq q7, q7, q5
    esp.vst.128.ip q7, a2, 16
    addi a3, a3, -16
    beqz a3, 2f
    esp.vld.128.ip q2, a4, 0
    j 1b
2:
    ret
    .size evl_pie_rgb565_difference, . - evl_pie_rgb565_difference
