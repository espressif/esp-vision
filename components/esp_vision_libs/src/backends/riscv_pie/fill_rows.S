/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */

    .text
    .balign 4
    .global evl_pie_fill_bytes
    .type evl_pie_fill_bytes, @function

/* a0 is 16-byte aligned, a1 is a positive multiple of 16, and a2 is
 * a replicated pixel in native little-endian byte order.
 */
evl_pie_fill_bytes:
    esp.movi.32.q q0, a2, 0
    esp.movi.32.q q0, a2, 1
    esp.movi.32.q q0, a2, 2
    esp.movi.32.q q0, a2, 3
1:
    esp.vst.128.ip q0, a0, 16
    addi a1, a1, -16
    bnez a1, 1b
    ret
    .size evl_pie_fill_bytes, . - evl_pie_fill_bytes
