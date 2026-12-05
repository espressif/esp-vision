/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef VISION_LIBS_S2_IMAGE_WORKLOAD_CONTRACT_H
#define VISION_LIBS_S2_IMAGE_WORKLOAD_CONTRACT_H

#ifdef __cplusplus
extern "C" {
#endif

/* ESP-IDF/PSRAM fixture. Reports measurements, not a performance SLA.
 * Returns zero only after all pixels and per-call ownership checks pass. */
int vision_libs_s2_image_workload_contract(void);

#ifdef __cplusplus
}
#endif
#endif
