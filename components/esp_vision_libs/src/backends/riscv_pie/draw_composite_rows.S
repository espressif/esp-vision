/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */

    .section .text.evl_pie_gray8_composite_blocks, "ax", @progbits
    .balign 4
    .global evl_pie_gray8_composite_blocks
    .type evl_pie_gray8_composite_blocks, @function

/* a0 = destination, a1 = source, a2 = pixels, a3 = foreground weight,
 * a4 = background weight. Both pointers are 16-byte aligned; pixels is a
 * positive multiple of 16. The weights sum to 256, so their weighted sum
 * is at most 65280 and fits in unsigned 16-bit lanes.
 */
evl_pie_gray8_composite_blocks:
    addi sp, sp, -16
    sw s0, 0(sp)
    sw s1, 4(sp)
    esp.movx.r.cfg s0
    esp.movx.r.sar s1
    andi a5, s0, -497
    esp.movx.w.cfg a5
    li a5, 0
    esp.movx.w.sar a5
    sh a3, 8(sp)
    sh a4, 10(sp)
    li a5, 8
    sh a5, 12(sp)
    addi a5, sp, 8
    esp.vldbc.16.ip q4, a5, 2
    esp.vldbc.16.ip q5, a5, 2
    esp.vldbc.16.ip q6, a5, 2
    mv a5, a0
1:
    esp.vldext.u8.ip q0, q1, a1, 16
    esp.vldext.u8.ip q2, q3, a5, 16
    esp.vmul.u16 q0, q0, q4
    esp.vmul.u16 q1, q1, q4
    esp.vmul.u16 q2, q2, q5
    esp.vmul.u16 q3, q3, q5
    esp.vadd.u16 q0, q0, q2
    esp.vadd.u16 q1, q1, q3
    esp.vsrd.16 q0, q0, q6
    esp.vsrd.16 q1, q1, q6
    esp.vunzip.8 q0, q1
    esp.vst.128.ip q0, a0, 16
    addi a2, a2, -16
    bnez a2, 1b
    esp.movx.w.sar s1
    esp.movx.w.cfg s0
    lw s0, 0(sp)
    lw s1, 4(sp)
    addi sp, sp, 16
    ret
    .size evl_pie_gray8_composite_blocks, . - evl_pie_gray8_composite_blocks
