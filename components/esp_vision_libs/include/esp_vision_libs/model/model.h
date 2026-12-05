/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_libs/model/model.h
 * @details Functions require ESP_VISION_LIBS_HAS_INFERENCE; profiling additionally requires
 *     ESP_VISION_LIBS_HAS_ESPDL. FILE uses the application C filesystem, COPY copies asset bytes,
 *     BORROW requires aligned immutable storage until unload. Initialize model output handles to
 *     NULL. Task profile selection belongs to task configurations. Metadata pointers expire at
 *     unload; synchronize getters with unload. Computation is synchronous and may return BUSY.
 * @brief Model, tensor, and inference APIs.
 */
#ifndef ESP_VISION_LIBS_INFERENCE_H
#define ESP_VISION_LIBS_INFERENCE_H

#include "esp_vision_libs/model/tensor.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ESP_VISION_LIBS_FILE = 0,
    ESP_VISION_LIBS_MEMORY_COPY = 1,
    ESP_VISION_LIBS_MEMORY_BORROW = 2
} esp_vision_libs_source_kind_t;

/** @brief FILE uses path; COPY/BORROW use data and size_bytes. BORROW storage outlives the model. */
typedef struct {
    esp_vision_libs_source_kind_t kind;
    const char *path;
    const void *data;
    size_t size_bytes;
} esp_vision_libs_asset_source_t;

typedef struct esp_vision_libs_model *esp_vision_libs_model_t;

/** @brief Per-call normalization and image preparation. Used std values are finite and nonzero; pad is RGB8. */
typedef struct {
    float mean[3], std[3];
    bool rgb_swap, letterbox;
    esp_vision_libs_color_t pad;
    esp_vision_libs_interpolation_t interpolation;
} esp_vision_libs_preprocess_config_t;

typedef enum {
    ESP_VISION_LIBS_ESPDL = 0,
    ESP_VISION_LIBS_TFLITE = 1
} esp_vision_libs_backend_t;

typedef enum {
    ESP_VISION_LIBS_EXECUTION_SINGLE_CORE = 0,
    ESP_VISION_LIBS_EXECUTION_AUTO = 1
} esp_vision_libs_execution_mode_t;

/** @brief Resize and letterbox mapping; tensor content coordinates map back using inverse_x/inverse_y after removing pad_left/pad_top. */
typedef struct {
    uint32_t source_width, source_height;
    uint32_t tensor_width, tensor_height;
    uint32_t resized_width, resized_height;
    int32_t pad_left, pad_top;
    float inverse_x, inverse_y;
} esp_vision_libs_preprocess_transform_t;

/** @brief Task-neutral model loading; labels may be NULL, arena_limit_bytes does not cover every external allocation. */
typedef struct {
    esp_vision_libs_backend_t backend;
    esp_vision_libs_asset_source_t weights;
    const esp_vision_libs_asset_source_t *labels;
    size_t arena_limit_bytes;
} esp_vision_libs_model_config_t;

typedef struct {
    esp_vision_libs_backend_t backend;
    size_t input_count, output_count;
    const char *const *labels;
    size_t label_count;
    size_t weights_size_bytes, arena_bytes, owned_internal_bytes, owned_psram_bytes;
    bool can_run_image;
} esp_vision_libs_model_info_t;

typedef struct {
    size_t internal_bytes, psram_bytes, flash_bytes;
} esp_vision_libs_profile_memory_t;

typedef struct {
    esp_vision_libs_profile_memory_t fbs_model, parameter, parameter_copy, variable, others, total;
    uint64_t total_latency_us;
    bool latency_valid;
} esp_vision_libs_model_profile_t;

typedef struct {
    const char *name, *type;
    uint64_t latency_us;
    bool latency_valid;
} esp_vision_libs_module_profile_t;

typedef struct {
    esp_vision_libs_module_profile_t *items;
    size_t capacity, count, required_count;
} esp_vision_libs_module_profile_buffer_t;

#if ESP_VISION_LIBS_HAS_INFERENCE

/* The output handle must initially be NULL; failures preserve it. */
/**
 * @brief Load task-neutral weights and optional labels into a context-owned model.
 * @param[in] context Live context; serialize destruction with every user and child object.
 * @param[in] config Required caller-owned configuration, including any nested arrays, borrowed for
 *     this call.
 * @param[out] out Required output handle address; initialize *out to NULL. Failure preserves it.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_model_load(
    esp_vision_libs_context_t context,
    const esp_vision_libs_model_config_t *config,
    esp_vision_libs_model_t *out);

/**
 * @brief Borrow model metadata, labels and memory totals until unload.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_model_get_info(
    esp_vision_libs_model_t model,
    esp_vision_libs_model_info_t *out);

/**
 * @brief Borrow tensor shape and quantization metadata until unload.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[in] direction INPUT or OUTPUT tensor collection.
 * @param[in] index Zero-based tensor index within the selected collection.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_model_get_tensor_info(
    esp_vision_libs_model_t model,
    esp_vision_libs_tensor_direction_t direction,
    size_t index,
    esp_vision_libs_tensor_info_t *out);

/* AUTO delegates split selection to ESP-DL. Availability describes the build,
 * and does not imply that a particular model has any eligible operators. */
/**
 * @brief Query build support for a backend execution mode.
 * @param[in] backend Backend whose compiled support is queried.
 * @param[in] mode SINGLE_CORE or AUTO; availability does not imply eligible operators in a model.
 * @return true when the requested check succeeds, otherwise false; see the function and file
 *     restrictions.
 */
bool esp_vision_libs_model_supports_execution_mode(
    esp_vision_libs_backend_t backend,
    esp_vision_libs_execution_mode_t mode);

/* New models use SINGLE_CORE. Set the mode between synchronous operations.
 * Both calls can return BUSY while the context is in use. Failed sets retain
 * the previous mode; the getter writes *out only on success. */
/**
 * @brief Change a model execution mode between synchronous operations.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[in] mode SINGLE_CORE or AUTO; availability does not imply eligible operators in a model.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_model_set_execution_mode(
    esp_vision_libs_model_t model,
    esp_vision_libs_execution_mode_t mode);

/**
 * @brief Read the current model execution mode.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_model_get_execution_mode(
    esp_vision_libs_model_t model,
    esp_vision_libs_execution_mode_t *out);

/**
 * @brief Run raw tensors and copy native tensor bytes into caller-owned outputs.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[in] inputs input_count immutable tensor views with exact metadata byte sizes.
 * @param[in] input_count Number of inputs, equal to model metadata input_count.
 * @param[in,out] outputs output_count caller-owned tensor buffers; native dtype and quantization
 *     are preserved.
 * @param[in] output_count Number of outputs, equal to model metadata output_count.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_model_run(
    esp_vision_libs_model_t model,
    const esp_vision_libs_tensor_view_t *inputs,
    size_t input_count,
    esp_vision_libs_tensor_buffer_t *outputs,
    size_t output_count);

/**
 * @brief Preprocess one image with per-call settings and run raw inference.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[in] image Borrowed image descriptor and pixels; coordinates are in this image.
 * @param[in] preprocess Per-call mean/std, channel order, letterboxing and sampling settings; std
 *     must be finite and nonzero.
 * @param[in,out] outputs output_count caller-owned tensor buffers; native dtype and quantization
 *     are preserved.
 * @param[in] output_count Number of outputs, equal to model metadata output_count.
 * @param[out] transform Optional source-to-tensor geometry description; published only on success.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_model_run_image(
    esp_vision_libs_model_t model,
    const esp_vision_libs_image_view_t *image,
    const esp_vision_libs_preprocess_config_t *preprocess,
    esp_vision_libs_tensor_buffer_t *outputs,
    size_t output_count,
    esp_vision_libs_preprocess_transform_t *transform);

/* Success clears the caller's handle; failure leaves it unchanged. */
/**
 * @brief Release model resources and clear the handle on success.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_model_unload(esp_vision_libs_model_t *model);

#if ESP_VISION_LIBS_HAS_ESPDL
/**
 * @brief Read ESP-DL memory and per-module latency profiles.
 * @param[in] model Live loaded model; borrowed metadata expires when it is unloaded.
 * @param[out] out Required caller-owned result descriptor; initialize storage and capacity before
 *     buffer-result calls.
 * @param[in,out] modules Required caller-owned module profile descriptor; zero capacity may query
 *     required_count. Names/types are borrowed until unload.
 * @return ESP_VISION_LIBS_OK on success; otherwise a status from esp_vision_libs_status_t. See
 *     the component C API guide for ownership, capacity and failure rules.
 */
esp_vision_libs_status_t esp_vision_libs_model_get_profile(
    esp_vision_libs_model_t model,
    esp_vision_libs_model_profile_t *out,
    esp_vision_libs_module_profile_buffer_t *modules);

#endif

#endif // ESP_VISION_LIBS_HAS_INFERENCE
#ifdef __cplusplus
}
#endif
#endif // ESP_VISION_LIBS_INFERENCE_H
