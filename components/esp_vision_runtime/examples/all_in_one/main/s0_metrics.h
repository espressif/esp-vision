/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* S0 measurement-only API. Call from one harness task, never an ISR. Phase
 * labels are copied; snapshots and phases must not overlap or nest. No heap
 * tracing or other local heap-minimum monitor may run concurrently.
 * Initialize before the baseline, so measurement buffers and stdio warm-up
 * are included in the baseline. Measurement buffers have static storage.
 * Keep task deletion serialized with snapshot calls: FreeRTOS returns borrowed
 * task-name pointers, copied immediately here before the next harness action.
 * CPU deltas use scheduler accounting and include capture overhead. Use stable
 * task sets and long observation windows for CPU acceptance, not per-frame p95.
 */
void s0_metrics_init(void);
bool s0_phase_begin(const char *phase, const char *case_name, int iteration);
void s0_phase_end(void);
void s0_snapshot(const char *phase, const char *case_name, int iteration);
void s0_tasks_snapshot(const char *phase, const char *case_name, int iteration);

#ifdef __cplusplus
}
#endif
