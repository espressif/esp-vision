/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef EVL_IMAGE_FEATURE_RESULT_H
#define EVL_IMAGE_FEATURE_RESULT_H

#include "esp_vision_libs/task/barcode.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FEATURE_LINES,
    FEATURE_SEGMENTS,
    FEATURE_CIRCLES,
    FEATURE_RECTANGLES,
    FEATURE_QR,
    FEATURE_TAGS,
    FEATURE_TEMPLATE,
    FEATURE_EYE
} feature_op_t;

/** Optional request for the firmware binding. Detection is synchronous.
 * After the result sizes are known, allocate supplies disjoint, aligned caller-owned
 * buffers of the requested sizes. It runs at most once inside the native scope and
 * must return a status without unwinding that scope. The pointers stay with the
 * caller on all outcomes. On entry the normal descriptors have no storage.
 */
typedef struct {
    esp_vision_libs_status_t (*allocate)(void *user, size_t items_bytes, size_t payload_bytes,
                                         void **items, uint8_t **payload);
    void *user;
    void *items;
    uint8_t *payload;
    /* Preserve the Python line detectors' legacy axis convention. */
    bool legacy_line_axes;
    /* Use strict corner maxima for Python rectangle detection. */
    bool legacy_quad_peaks;
} evl_feature_reservation_t;

#ifdef __cplusplus
}
#endif

#endif
