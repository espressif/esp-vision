/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
    .text

    .macro load_sentinels
    ee.vld.128.ip q0, a2, 16
    ee.vld.128.ip q1, a2, 16
    ee.vld.128.ip q2, a2, 16
    ee.vld.128.ip q3, a2, 16
    ee.vld.128.ip q4, a2, 16
    ee.vld.128.ip q5, a2, 16
    ee.vld.128.ip q6, a2, 16
    ee.vld.128.ip q7, a2, 16
    .endm

    .align 4
    .global cp3_clobber
    .type cp3_clobber, @function
cp3_clobber:
    entry sp, 32
    load_sentinels
    movi a8, 7
    wur.sar_byte a8
    retw
    .size cp3_clobber, .-cp3_clobber

    .align 4
    .global cp3_roundtrip
    .type cp3_roundtrip, @function
cp3_roundtrip:
    entry sp, 32
    load_sentinels
    movi a8, 13
    wur.sar_byte a8
    /* CP3 registers stay live while the higher-priority peer overwrites
     * its own CP3 register file on this same core. */
    mov a10, a4
    call8 cp3_preempt
    ee.vst.128.ip q0, a3, 16
    ee.vst.128.ip q1, a3, 16
    ee.vst.128.ip q2, a3, 16
    ee.vst.128.ip q3, a3, 16
    ee.vst.128.ip q4, a3, 16
    ee.vst.128.ip q5, a3, 16
    ee.vst.128.ip q6, a3, 16
    ee.vst.128.ip q7, a3, 16
    rur.sar_byte a2
    retw
    .size cp3_roundtrip, .-cp3_roundtrip
