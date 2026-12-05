/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
    .text

    /* Count a column of zero pixels as the signed value -3..0. */
    .macro zero_column dst
    ee.vld.128.ip \dst, a2, 16
    ee.vld.128.ip q3, a3, 16
    ee.vld.128.ip q4, a4, 16
    ee.vcmp.eq.s8 \dst, \dst, q7
    ee.vcmp.eq.s8 q3, q3, q7
    ee.vcmp.eq.s8 q4, q4, q7
    ee.vadds.s8 \dst, \dst, q3
    ee.vadds.s8 \dst, \dst, q4
    .endm

    /* a2..a4 address the three preceding aligned vectors.
     * a5 points at the first output block, a6 is the number of blocks,
     * a7 is the signed byte limit repeated four times. */
    .macro morphology name, erode
    .align 4
    .global \name
    .type \name, @function
\name:
    entry sp, 32
    beqz a6, 2f
    ee.zero.q q7
    ee.movi.32.q q5, a7, 0
    ee.movi.32.q q5, a7, 1
    ee.movi.32.q q5, a7, 2
    ee.movi.32.q q5, a7, 3
    rur.sar_byte a13
    movi a9, 15
    movi a10, 1
    zero_column q0
    zero_column q1
    loopgtz a6, 1f
    addi a8, a3, -16
    ee.vld.128.ip q6, a8, 0
    zero_column q2
    wur.sar_byte a9
    ee.src.q q3, q0, q1
    wur.sar_byte a10
    ee.src.q q4, q1, q2
    ee.vadds.s8 q3, q3, q4
    ee.vadds.s8 q3, q3, q1
    .if \erode
    ee.vcmp.lt.s8 q3, q3, q5
    ee.notq q3, q3
    ee.andq q6, q6, q3
    .else
    ee.vcmp.gt.s8 q3, q3, q5
    ee.orq q6, q6, q3
    .endif
    ee.vst.128.ip q6, a5, 16
    ee.orq q0, q1, q1
    ee.orq q1, q2, q2
1:
    wur.sar_byte a13
2:
    retw
    .size \name, .-\name
    .endm

    morphology evl_s3_gray3_erode_blocks, 1
    morphology evl_s3_gray3_dilate_blocks, 0
