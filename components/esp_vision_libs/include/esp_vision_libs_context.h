/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs_context.h
 * @details Always declared. Zero limits authorize zero bytes, not unlimited allocation.
 *     Context-owned allocations and workspaces are separate from caller pixels and borrowed assets.
 *     accounting_complete=false means external allocations are not fully measured. Image dimensions
 *     are 1..32767; GRAY1 rows contain packed 32-bit words, other formats use their stated byte
 *     order. Refer to the component C API guide for layout, alias and budget rules.
 * @brief Context management and capability discovery.
 *
 * Include the header for each operation family you use. Its declarations are
 * available when the corresponding ESP_VISION_LIBS_HAS_* macro is 1.
 * Context computation and mutation return BUSY on contention.
 * Synchronize object destruction with all users of that object.
 */
#ifndef ESP_VISION_LIBS_CORE_CONTEXT_H
#define ESP_VISION_LIBS_CORE_CONTEXT_H
#include "esp_vision_libs_types.h"

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

/* These macros reflect the component configuration in the consuming build. */
#if defined(CONFIG_ESP_VISION_LIBS_IMAGE) && CONFIG_ESP_VISION_LIBS_IMAGE
#define ESP_VISION_LIBS_HAS_IMAGE 1
#else
#define ESP_VISION_LIBS_HAS_IMAGE 0
#endif

#if defined(CONFIG_ESP_VISION_LIBS_FEATURES) && CONFIG_ESP_VISION_LIBS_FEATURES
#define ESP_VISION_LIBS_HAS_FEATURES 1
#else
#define ESP_VISION_LIBS_HAS_FEATURES 0
#endif

#if defined(CONFIG_ESP_VISION_LIBS_CODEC) && CONFIG_ESP_VISION_LIBS_CODEC
#define ESP_VISION_LIBS_HAS_CODEC 1
#else
#define ESP_VISION_LIBS_HAS_CODEC 0
#endif

#if defined(CONFIG_ESP_VISION_LIBS_PNG_DECODE) && CONFIG_ESP_VISION_LIBS_PNG_DECODE
#define ESP_VISION_LIBS_HAS_PNG_DECODE 1
#else
#define ESP_VISION_LIBS_HAS_PNG_DECODE 0
#endif

#if defined(CONFIG_ESP_VISION_LIBS_BARCODE) && CONFIG_ESP_VISION_LIBS_BARCODE
#define ESP_VISION_LIBS_HAS_BARCODE 1
#else
#define ESP_VISION_LIBS_HAS_BARCODE 0
#endif

#if defined(CONFIG_ESP_VISION_LIBS_ESPDL) && CONFIG_ESP_VISION_LIBS_ESPDL
#define ESP_VISION_LIBS_HAS_ESPDL 1
#else
#define ESP_VISION_LIBS_HAS_ESPDL 0
#endif

#if defined(CONFIG_ESP_VISION_LIBS_TFLITE) && CONFIG_ESP_VISION_LIBS_TFLITE
#define ESP_VISION_LIBS_HAS_TFLITE 1
#else
#define ESP_VISION_LIBS_HAS_TFLITE 0
#endif

#if defined(CONFIG_ESP_VISION_LIBS_TRACKING) && CONFIG_ESP_VISION_LIBS_TRACKING
#define ESP_VISION_LIBS_HAS_TRACKING 1
#else
#define ESP_VISION_LIBS_HAS_TRACKING 0
#endif

#define ESP_VISION_LIBS_HAS_INFERENCE (ESP_VISION_LIBS_HAS_ESPDL || ESP_VISION_LIBS_HAS_TFLITE)

#define ESP_VISION_LIBS_CAP_BACKEND_ESPDL (UINT32_C(1) << 0)
#define ESP_VISION_LIBS_CAP_BACKEND_TFLITE (UINT32_C(1) << 1)
#define ESP_VISION_LIBS_CAP_CODEC_JPEG (UINT32_C(1) << 0)
#define ESP_VISION_LIBS_CAP_CODEC_PNG (UINT32_C(1) << 1)
#define ESP_VISION_LIBS_CAP_CODEC_BMP (UINT32_C(1) << 2)
#define ESP_VISION_LIBS_CAP_CODEC_PNM (UINT32_C(1) << 3)
#define ESP_VISION_LIBS_CAP_TASK_DETECT_ESPDET (UINT32_C(1) << 0)
#define ESP_VISION_LIBS_CAP_TASK_DETECT_PEDESTRIAN (UINT32_C(1) << 1)
#define ESP_VISION_LIBS_CAP_TASK_DETECT_YOLO11 (UINT32_C(1) << 2)
#define ESP_VISION_LIBS_CAP_TASK_CLASSIFY_IMAGENET (UINT32_C(1) << 3)
#define ESP_VISION_LIBS_CAP_TASK_POSE_COCO17 (UINT32_C(1) << 4)
#define ESP_VISION_LIBS_CAP_TASK_OCR_DETECT_DB (UINT32_C(1) << 5)
#define ESP_VISION_LIBS_CAP_TASK_OCR_RECOGNIZE_CTC (UINT32_C(1) << 6)
#define ESP_VISION_LIBS_CAP_TASK_TRACK_NANOTRACK (UINT32_C(1) << 7)

#ifdef __cplusplus
extern "C" {
#endif

typedef struct esp_vision_libs_context *esp_vision_libs_context_t;

/** @brief Explicit byte budgets per memory pool; zero is a zero limit, not unlimited. */
typedef struct {
    size_t workspace_internal_bytes, workspace_psram_bytes;
    size_t persistent_internal_limit, persistent_psram_limit;
    size_t total_peak_internal_limit, total_peak_psram_limit;
    bool allow_psram_fallback_to_internal;
} esp_vision_libs_context_config_t;

/** @brief Context ownership and workspace byte counts, excluding caller storage. */
typedef struct {
    size_t owned_internal_current, owned_internal_peak;
    size_t owned_psram_current, owned_psram_peak;
    size_t workspace_internal_reserved, workspace_psram_reserved;
    size_t workspace_internal_high_water, workspace_psram_high_water;
    size_t model_arena_bytes, borrowed_asset_bytes;
    bool accounting_complete;
} esp_vision_libs_memory_info_t;

/** @brief Compiled capability masks; pixel format enum values index pixel_formats bits. */
typedef struct {
    uint64_t pixel_formats;
    uint32_t codec_decode_mask, codec_encode_mask;
    uint32_t backend_mask, tag_families;
    uint32_t espdl_task_mask, tflite_task_mask;
    uint32_t max_image_dimension;
    size_t borrowed_model_alignment;
} esp_vision_libs_capabilities_t;

/**
 * @brief Read the component semantic version compiled into this binary.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_get_version(esp_vision_libs_version_t *out);

/**
 * @brief Read compiled backend, task, codec and format masks.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_get_capabilities(esp_vision_libs_capabilities_t *out);

/* The output handle must initially be NULL; failures preserve it. */
/**
 * @brief Create a context and reserve its configured workspaces.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required output handle address; initialize *out to NULL. Failure preserves it.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_context_create(
    const esp_vision_libs_context_config_t *config,
    esp_vision_libs_context_t *out);

/**
 * @brief Snapshot context-owned memory, peaks and accounting coverage.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_context_get_memory_info(
    esp_vision_libs_context_t context,
    esp_vision_libs_memory_info_t *out);

/* Clears the caller's handle on success; failures leave it unchanged. */
/**
 * @brief Release a context after releasing all of its children.
 * @param[in,out] context Handle address; success clears it and failure leaves it unchanged.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_context_destroy(esp_vision_libs_context_t *context);

#ifdef __cplusplus
}
#endif
#endif
