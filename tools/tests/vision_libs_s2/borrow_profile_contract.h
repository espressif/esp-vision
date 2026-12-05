/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef VISION_LIBS_S2_BORROW_PROFILE_CONTRACT_H
#define VISION_LIBS_S2_BORROW_PROFILE_CONTRACT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* EDL2 only. A separate SPIRAM_RODATA=n build may require a real DROM source.
 * No flash mapping, writes or filesystem operations are performed here. */
int vision_libs_s2_borrow_profile_contract(const uint8_t *weights, size_t bytes,
                                           size_t arena_limit, bool require_flash_source);
#ifdef __cplusplus
}
#endif
#endif
