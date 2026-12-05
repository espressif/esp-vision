/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */

    .text

/* For each aligned center vector, the caller proves both adjacent aligned
 * vectors lie in the active row. Advance the pointer by one center vector. */
    .macro neighborhood_vectors ptr, left, center, right, bytes=1
    esp.vld.128.ip \left, \ptr, 16
    esp.vld.128.ip \center, \ptr, 16
    esp.vld.128.ip \right, \ptr, -16
    li a5, 16 - \bytes
    esp.movx.w.sar.bytes a5
    esp.src.q \left, \left, \center
    li a5, \bytes
    esp.movx.w.sar.bytes a5
    esp.src.q \right, \center, \right
    .endm

#ifdef ESP_VISION_LIBS_RISCV_PIE_MEDIAN
    .pushsection .rodata
.Lmedian_quantization:
    .byte 0xfc
    .popsection

    .macro sort_pair first, second, tmp
    esp.vmin.u8 \tmp, \first, \second
    esp.vmax.u8 \second, \first, \second
    esp.orq \first, \tmp, \tmp
    .endm

/* a0-a2 point to the preceding vectors, a3 to the first output vector, and a4
 * gives a positive count of 16-pixel blocks. Apply the same pruned fourth-rank
 * network as gray3_fourth; bracketed logical indices identify each wire. */
    .balign 4
    .global evl_pie_gray3_median_blocks
    .type evl_pie_gray3_median_blocks, @function
evl_pie_gray3_median_blocks:
    addi sp, sp, -64
    addi t3, sp, 0                    /* [1] */
    addi t4, sp, 16                   /* [6] */
    addi t5, sp, 32                   /* [7] */
    mv a6, a4
    esp.movx.r.sar.bytes a4
1:
    addi t6, sp, 48                   /* [8] */
    neighborhood_vectors a0, q0, q1, q2
    esp.vst.128.ip q1, t3, 0
    neighborhood_vectors a1, q3, q4, q5
    neighborhood_vectors a2, q6, q7, q1
    esp.vst.128.ip q6, t4, 0
    esp.vst.128.ip q7, t5, 0
    esp.vst.128.ip q1, t6, 0

    sort_pair q0, q3, q6              /* (0,3) */
    esp.vld.128.ip q1, t3, 0
    esp.vld.128.ip q7, t5, 0
    sort_pair q1, q7, q6              /* (1,7) */
    sort_pair q2, q5, q6              /* (2,5) */
    esp.vst.128.ip q1, t3, 0
    esp.vld.128.ip q6, t6, 0
    sort_pair q4, q6, q1              /* (4,8) */
    sort_pair q0, q7, q1              /* (0,7) */
    sort_pair q2, q4, q1              /* (2,4) */
    esp.vmax.u8 q2, q0, q2            /* [2] = max(0,2), [0] dead */
    sort_pair q3, q6, q0              /* (3,8) */
    esp.vld.128.ip q0, t4, 0
    sort_pair q5, q0, q1              /* (5,6), q0 now holds [6] */
    esp.vmin.u8 q7, q7, q6            /* [7] = min(7,8), [8] dead */
    esp.vld.128.ip q1, t3, 0
    sort_pair q1, q3, q6              /* (1,3) */
    sort_pair q4, q5, q6              /* (4,5) */
    esp.vmax.u8 q4, q1, q4            /* [4] = max(1,4) */
    esp.vmin.u8 q3, q3, q0            /* [3] = min(3,6) */
    esp.vmin.u8 q5, q5, q7            /* [5] = min(5,7) */
    sort_pair q2, q4, q0              /* (2,4) */
    sort_pair q3, q5, q0              /* (3,5) */
    esp.vmax.u8 q3, q2, q3            /* [3] = max(2,3) */
    esp.vmin.u8 q4, q4, q5            /* [4] = min(4,5) */
    esp.vmin.u8 q3, q3, q4            /* fourth smallest */
    la t6, .Lmedian_quantization
    esp.vldbc.8.ip q0, t6, 0
    esp.andq q3, q3, q0
    esp.vst.128.ip q3, a3, 16
    addi a6, a6, -1
    bnez a6, 1b
    esp.movx.w.sar.bytes a4
    addi sp, sp, 64
    ret
    .size evl_pie_gray3_median_blocks, . - evl_pie_gray3_median_blocks

    .macro sort_reg_slot reg, slot
    addi t3, sp, \slot
    esp.vld.128.ip q5, t3, 0
    sort_pair \reg, q5, q7
    esp.vst.128.ip q5, t3, 0
    .endm

    .macro sort_slots first, second
    addi t3, sp, \first
    addi t4, sp, \second
    esp.vld.128.ip q5, t3, 0
    esp.vld.128.ip q6, t4, 0
    sort_pair q5, q6, q7
    esp.vst.128.ip q5, t3, 0
    esp.vst.128.ip q6, t4, 0
    .endm

    .macro rank_store reg, slot
    addi t3, sp, \slot
    esp.vst.128.ip \reg, t3, 0
    .endm

/* a0-a4 have the same contract as evl_pie_gray3_median_blocks; a5 is
 * the 1-based rank. Keep wires 0..4 resident in q0..4 and wires 5..8
 * in 16-byte stack slots (offset = wire * 16). */
    .balign 4
    .global evl_pie_gray3_rank_blocks
    .type evl_pie_gray3_rank_blocks, @function
evl_pie_gray3_rank_blocks:
    addi sp, sp, -144
    addi a7, a5, -1
    slli a7, a7, 4
    add a7, sp, a7
    la t6, .Lmedian_quantization
    esp.movx.r.sar.bytes t5
1:
    neighborhood_vectors a0, q0, q1, q2
    neighborhood_vectors a1, q3, q4, q5
    rank_store q5, 80
    neighborhood_vectors a2, q5, q6, q7
    rank_store q5, 96
    rank_store q6, 112
    rank_store q7, 128

    // The same full sorting network as gray3_percentile.
    sort_pair q0, q3, q7
    sort_reg_slot q1, 112
    sort_reg_slot q2, 80
    sort_reg_slot q4, 128
    sort_reg_slot q0, 112
    sort_pair q2, q4, q7
    sort_reg_slot q3, 128
    sort_slots 80, 96
    sort_pair q0, q2, q7
    sort_pair q1, q3, q7
    sort_reg_slot q4, 80
    sort_slots 112, 128
    sort_pair q1, q4, q7
    sort_reg_slot q3, 96
    sort_slots 80, 112
    sort_pair q0, q1, q7
    sort_pair q2, q4, q7
    sort_reg_slot q3, 80
    sort_slots 96, 128
    sort_pair q2, q3, q7
    sort_reg_slot q4, 80
    sort_slots 96, 112
    sort_pair q1, q2, q7
    sort_pair q3, q4, q7
    sort_slots 80, 96

    rank_store q0, 0
    rank_store q1, 16
    rank_store q2, 32
    rank_store q3, 48
    rank_store q4, 64
    mv t4, a7
    esp.vld.128.ip q7, t4, 0
    esp.vldbc.8.ip q0, t6, 0
    esp.andq q7, q7, q0
    esp.vst.128.ip q7, a3, 16
    addi a4, a4, -1
    bnez a4, 1b
    esp.movx.w.sar.bytes t5
    addi sp, sp, 144
    ret
    .size evl_pie_gray3_rank_blocks, . - evl_pie_gray3_rank_blocks
#endif

#ifdef ESP_VISION_LIBS_RISCV_PIE_MORPHOLOGY
    .macro count_nonzero ptr, center, lanes, bytes
    neighborhood_vectors \ptr, q0, q1, q2, \bytes
    .if \center
    esp.orq q6, q1, q1
    .endif
    esp.vcmp.lt.u\lanes q0, q4, q0
    esp.vcmp.lt.u\lanes q1, q4, q1
    esp.vcmp.lt.u\lanes q2, q4, q2
    esp.vadd.s\lanes q3, q3, q0
    esp.vadd.s\lanes q3, q3, q1
    esp.vadd.s\lanes q3, q3, q2
    .endm

/* Nonzero lanes contribute -1. Each sum is in -9..0. Erosion retains
 * the original when -count < cutoff-8; dilation sets every lane bit when
 * -count < -cutoff. The comparison threshold is supplied in a5. */
    .macro morphology_kernel name, merge, lanes, bytes
    .balign 4
    .global evl_pie_\name\()_blocks
    .type evl_pie_\name\()_blocks, @function
evl_pie_\name\()_blocks:
    esp.movx.r.sar.bytes t5
    esp.xorq q4, q4, q4
    .if \lanes == 8
        andi a5, a5, 255
        li a6, 0x01010101
    .else
        slli a5, a5, 16
        srli a5, a5, 16
        li a6, 0x00010001
    .endif
    mul a5, a5, a6
    esp.movi.32.q q5, a5, 0
    esp.movi.32.q q5, a5, 1
    esp.movi.32.q q5, a5, 2
    esp.movi.32.q q5, a5, 3
1:
    esp.xorq q3, q3, q3
    count_nonzero a0, 0, \lanes, \bytes
    count_nonzero a1, 1, \lanes, \bytes
    count_nonzero a2, 0, \lanes, \bytes
    esp.vcmp.lt.s\lanes q3, q3, q5
    \merge q6, q6, q3
    esp.vst.128.ip q6, a3, 16
    addi a4, a4, -1
    bnez a4, 1b
    esp.movx.w.sar.bytes t5
    ret
    .size evl_pie_\name\()_blocks, . - evl_pie_\name\()_blocks
    .endm

    morphology_kernel gray3_erode, esp.andq, 8, 1
    morphology_kernel gray3_dilate, esp.orq, 8, 1
    morphology_kernel rgb565_erode, esp.andq, 16, 2
    morphology_kernel rgb565_dilate, esp.orq, 16, 2
#endif
