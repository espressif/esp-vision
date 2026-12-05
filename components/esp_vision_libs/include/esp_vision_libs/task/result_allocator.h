/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/task/result_allocator.h
 * @brief Caller-owned result storage for variable-length detectors.
 */
#ifndef ESP_VISION_LIBS_TASK_RESULT_ALLOCATOR_H
#define ESP_VISION_LIBS_TASK_RESULT_ALLOCATOR_H

#include "esp_vision_libs_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Caller-owned storage returned by a result allocator. Capacities are in bytes. */
typedef struct {
    void *items;
    size_t items_capacity_bytes;
    uint8_t *payload;
    size_t payload_capacity_bytes;
} esp_vision_libs_result_storage_t;

/**
 * @brief Supply storage after a detector has counted its results in one scan.
 * @param[in] user Caller state, borrowed synchronously.
 * @param[in] items_bytes Required byte count for the typed result array.
 * @param[in] items_alignment Required alignment in bytes for that array.
 * @param[in] payload_bytes Required byte count for the optional unaligned payload.
 * @param[out] storage Initially zero; fill pointers and capacity in bytes. Leave payload
 *     fields zero when payload_bytes is zero.
 * @return ESP_VISION_LIBS_OK on success, or a failure status. The caller owns every allocation,
 *     including partial allocations on error. Libs invokes the callback at most once and skips
 *     it for zero results. Provide writable, disjoint buffers outside all inputs, descriptors
 *     and context memory. Keep borrowed data immutable and do not reenter the same context or
 *     unwind through Libs. Keep both allocations live until the outer call returns.
 */
typedef esp_vision_libs_status_t (*esp_vision_libs_allocate_results_fn)(
    void *user, size_t items_bytes, size_t items_alignment, size_t payload_bytes,
    esp_vision_libs_result_storage_t *storage);

/** @brief Synchronous allocator and caller state for variable-length detection results. */
typedef struct {
    esp_vision_libs_allocate_results_fn allocate;
    void *user;
} esp_vision_libs_result_allocator_t;

#ifdef __cplusplus
}
#endif
#endif
