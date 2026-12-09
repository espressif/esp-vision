/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/task/tracking.h
 * @details Functions require ESP_VISION_LIBS_HAS_TRACKING and ESP_VISION_LIBS_HAS_ESPDL. Initialize
 *     the output handle to NULL. Provide separate template, search and head assets. BORROW asset
 *     bytes stay aligned, immutable and readable until destroy. Call init before update; failed
 *     trackers must be destroyed. Success clears the handle on destroy; failures preserve cleanup
 *     responsibility.
 * @brief NanoTrack object tracking.
 */
#ifndef ESP_VISION_LIBS_TRACKING_H
#define ESP_VISION_LIBS_TRACKING_H

#include "esp_vision_libs/model/model.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct esp_vision_libs_tracker *esp_vision_libs_tracker_t;

typedef enum {
    ESP_VISION_LIBS_TRACKER_INVALID = 0,
    ESP_VISION_LIBS_TRACKER_NANOTRACK = 1
} esp_vision_libs_tracker_algorithm_t;

typedef struct {
    bool valid;
    esp_vision_libs_rect_t box;
    float score;
} esp_vision_libs_track_result_t;

typedef struct {
    esp_vision_libs_tracker_algorithm_t algorithm;
    /** Empty MEMORY_BORROW (NULL path/data, zero bytes) defers the template to init_with_template. Search and head remain required. */
    esp_vision_libs_asset_source_t template_model, search_model, head_model;
    /** Combined budget for the resident search/head arenas and temporary template arena. */
    size_t arena_limit_bytes;
} esp_vision_libs_tracker_config_t;

typedef struct {
    float score_threshold;
} esp_vision_libs_track_config_t;

#if ESP_VISION_LIBS_HAS_TRACKING && ESP_VISION_LIBS_HAS_ESPDL
/* The output handle must initially be NULL; failures preserve it. */
/**
 * @brief Create a stateful NanoTrack tracker from template, search and head assets.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required output handle address; initialize *out to NULL. Failure preserves it.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_tracker_create(
    esp_vision_libs_context_t context,
    const esp_vision_libs_tracker_config_t *config,
    esp_vision_libs_tracker_t *out);

/**
 * @brief Initialize or reinitialize a tracker from an explicit source-image ROI.
 * @param[in] tracker Live tracker handle; update requires successful initialization.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] roi Source-image rectangle; NULL selects the full image except where explicitly required.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_tracker_init(
    esp_vision_libs_tracker_t tracker,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi);

/**
 * @brief Initialize target features from a template asset borrowed for this call only.
 * @param[in] tracker Live tracker handle; search/head remain loaded. A failed initialization
 *     preserves previous target state.
 * @param[in] image Borrowed source pixels, immutable for this synchronous call.
 * @param[in] roi Required target rectangle, at least 10 by 10 pixels, contained in image.
 * @param[in] template_model Required asset descriptor. MEMORY_BORROW bytes must be 16-byte aligned
 *     and immutable until return; FILE uses the application C filesystem. No pointer from this
 *     asset is retained after return.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. A
 *     backend execution failure may poison the tracker as documented in the component C API guide.
 */
esp_vision_libs_status_t esp_vision_libs_tracker_init_with_template(
    esp_vision_libs_tracker_t tracker,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_asset_source_t *template_model);

/**
 * @brief Initialize with an additional ceiling on the temporary template arena.
 * @details Uses the smaller of this ceiling and the unused tracker arena budget.
 *     Zero forbids the template allocation and leaves the previous target intact.
 * @param[in] tracker Live tracker handle with its search and head models loaded.
 * @param[in] image Borrowed source pixels, immutable for this synchronous call.
 * @param[in] roi Required target rectangle, at least 10 by 10 pixels, contained in image.
 * @param[in] template_model Required asset descriptor. MEMORY_BORROW bytes must be 16-byte aligned
 *     and immutable until this call returns.
 * @param[in] template_arena_limit_bytes Maximum bytes for this call's temporary template arena.
 * @return ESP_VISION_LIBS_OK on success, ESP_VISION_LIBS_NO_MEMORY if the budget cannot fit the
 *     template arena, or another error from esp_vision_libs_status_t.
 */
esp_vision_libs_status_t esp_vision_libs_tracker_init_with_template_limit(
    esp_vision_libs_tracker_t tracker,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_asset_source_t *template_model,
    size_t template_arena_limit_bytes);

/**
 * @brief Advance an initialized tracker and return its box and score.
 * @param[in] tracker Live tracker handle; update requires successful initialization.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_tracker_update(
    esp_vision_libs_tracker_t tracker,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_track_config_t *config,
    esp_vision_libs_track_result_t *out);

/* Success clears the caller's handle; failure leaves it unchanged. */
/**
 * @brief Release tracker state and models, clearing the handle on success.
 * @param[in,out] tracker Handle address; success clears it and failure leaves it unchanged.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_tracker_destroy(esp_vision_libs_tracker_t *tracker);

#endif // ESP_VISION_LIBS_HAS_TRACKING && ESP_VISION_LIBS_HAS_ESPDL
#ifdef __cplusplus
}
#endif
#endif // ESP_VISION_LIBS_TRACKING_H
