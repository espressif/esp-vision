/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */

#include "sdkconfig.h"

    .macro threshold_bounds
    mul a3, a3, a6
    mul a4, a4, a6
    esp.movi.32.q q1, a3, 0
    esp.movi.32.q q1, a3, 1
    esp.movi.32.q q1, a3, 2
    esp.movi.32.q q1, a3, 3
    esp.movi.32.q q2, a4, 0
    esp.movi.32.q q2, a4, 1
    esp.movi.32.q q2, a4, 2
    esp.movi.32.q q2, a4, 3
    addi a5, a5, -1  /* Invert the outside-range mask when invert is false. */
    .endm

    .text
    .balign 4
    .global evl_pie_threshold_blocks
    .type evl_pie_threshold_blocks, @function

/* Keep the low bit of each lane. Multiplication gathers four bits into
 * the high byte: p0 + 2*p1 + 4*p2 + 8*p3. */
    .macro pack_four reg, lane
    esp.movi.32.a q0, \reg, \lane
    and \reg, \reg, a6
    mul \reg, \reg, a7
    srli \reg, \reg, 24
    .endm

/* a0=aligned GRAY8, a1=packed GRAY1, a2=number of pixels,
 * a3/a4=inclusive endpoints, a5=invert. No vector store alignment is
 * imposed on a1, which advances by exactly two bytes per block. */
evl_pie_threshold_blocks:
    li a6, 0x01010101
    li a7, 0x01020408
    threshold_bounds
1:
    esp.vld.128.ip q0, a0, 16
    esp.vcmp.lt.u8 q3, q0, q1
    esp.vcmp.lt.u8 q0, q2, q0
    esp.orq q0, q0, q3

    pack_four a3, 0
    pack_four a4, 1
    slli a4, a4, 4
    or a3, a3, a4
    xor a3, a3, a5
    sb a3, 0(a1)

    pack_four a3, 2
    pack_four a4, 3
    slli a4, a4, 4
    or a3, a3, a4
    xor a3, a3, a5
    sb a3, 1(a1)

    addi a1, a1, 2
    addi a2, a2, -16
    bnez a2, 1b
    ret
    .size evl_pie_threshold_blocks, . - evl_pie_threshold_blocks

#if CONFIG_IDF_TARGET_ESP32P4
/* Same inclusive test as the bitmap kernel. Keep the full comparison bytes
 * and write only aligned complete vectors. Load before any in-place store. */
    .balign 4
    .global evl_pie_threshold_gray8
    .type evl_pie_threshold_gray8, @function
evl_pie_threshold_gray8:
    li a6, 0x01010101
    threshold_bounds
    esp.movi.32.q q4, a5, 0
    esp.movi.32.q q4, a5, 1
    esp.movi.32.q q4, a5, 2
    esp.movi.32.q q4, a5, 3
1:
    esp.vld.128.ip q0, a0, 16
    esp.vcmp.lt.u8 q3, q0, q1
    esp.vcmp.lt.u8 q0, q2, q0
    esp.orq q0, q0, q3
    esp.xorq q0, q0, q4
    esp.vst.128.ip q0, a1, 16
    addi a2, a2, -16
    bnez a2, 1b
    ret
    .size evl_pie_threshold_gray8, . - evl_pie_threshold_gray8
#endif
