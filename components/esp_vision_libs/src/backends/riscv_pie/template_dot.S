/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */

#include "sdkconfig.h"

    .text
    .balign 4
    .global evl_pie_template_dot_u8
    .type evl_pie_template_dot_u8, @function
/* a0/a1: aligned source and pattern row bases; a2/a3: strides.
 * a4/a5: positive vector and row counts; a6: byte offset into source.
 * The caller proves every aligned load lies in its source row.
 */
evl_pie_template_dot_u8:
    esp.zero.xacc
    mv t0, a0
    mv t1, a1
    bnez a6, .Lunaligned
.Laligned_row:
    mv a0, t0
    mv a1, t1
    mv t2, a4
.Laligned_vector:
    esp.vld.128.ip q0, a0, 16
    esp.vld.128.ip q1, a1, 16
    esp.vmulas.u8.xacc q0, q1
    addi t2, t2, -1
    bnez t2, .Laligned_vector
    add t0, t0, a2
    add t1, t1, a3
    addi a5, a5, -1
    bnez a5, .Laligned_row
    j .Lresult
.Lunaligned:
    esp.movx.r.sar.bytes a0
    mv t3, a0
    mv a0, a6
    esp.movx.w.sar.bytes a0
.Lunaligned_row:
    mv a0, t0
    mv a1, t1
    mv t2, a4
    esp.vld.128.ip q0, a0, 16
.Lunaligned_vector:
    esp.vld.128.ip q1, a0, 16
    esp.vld.128.ip q2, a1, 16
    esp.src.q q3, q0, q1
    esp.vmulas.u8.xacc q3, q2
    esp.orq q0, q1, q1
    addi t2, t2, -1
    bnez t2, .Lunaligned_vector
    add t0, t0, a2
    add t1, t1, a3
    addi a5, a5, -1
    bnez a5, .Lunaligned_row
    mv a0, t3
    esp.movx.w.sar.bytes a0
.Lresult:
    /* The exact dot fits int32_t. S31 uses the same unsigned full-width
     * stack store as the FreeRTOS PIE context save. */
#if CONFIG_IDF_TARGET_ESP32S31
    addi sp, sp, -16
    mv a1, sp
    esp.st.u.xacc.ip a1, 0
    lw a0, 0(sp)
    addi sp, sp, 16
#else
    esp.movx.r.xacc.l a0
#endif
    ret
    .size evl_pie_template_dot_u8, . - evl_pie_template_dot_u8
