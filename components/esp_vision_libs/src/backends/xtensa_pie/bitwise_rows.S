/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
    .text

    /* Args: a2=left, a3=right, a4=out, a5=bytes. All pointers are 16-byte
     * aligned. The caller handles any tail and the FreeRTOS task context. */
    .macro bitwise name, op, invert=0
    .align 4
    .global \name
    .type \name, @function
\name:
    entry sp, 32
    srli a5, a5, 4
    loopgtz a5, 1f
    ee.vld.128.ip q0, a2, 16
    ee.vld.128.ip q1, a3, 16
    \op q0, q0, q1
    .if \invert
    ee.notq q0, q0
    .endif
    ee.vst.128.ip q0, a4, 16
1:
    retw
    .size \name, .-\name
    .endm

    bitwise evl_s3_pie_and, ee.andq
    bitwise evl_s3_pie_nand, ee.andq, 1
    bitwise evl_s3_pie_or, ee.orq
    bitwise evl_s3_pie_nor, ee.orq, 1
    bitwise evl_s3_pie_xor, ee.xorq
    bitwise evl_s3_pie_xnor, ee.xorq, 1

    /* Args: a2=input, a3=output, a4=bytes. The caller handles tails and CP3 task admission. */
    .align 4
    .global evl_xtensa_pie_invert_blocks
    .type evl_xtensa_pie_invert_blocks, @function
evl_xtensa_pie_invert_blocks:
    entry sp, 32
    srli a4, a4, 4
    loopgtz a4, 1f
    ee.vld.128.ip q0, a2, 16
    ee.notq q0, q0
    ee.vst.128.ip q0, a3, 16
1:
    retw
    .size evl_xtensa_pie_invert_blocks, .-evl_xtensa_pie_invert_blocks
