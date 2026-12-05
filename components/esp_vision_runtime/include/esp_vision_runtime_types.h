/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * @file esp_vision_runtime_types.h
 * @brief Runtime input, result, model, source and plan contracts.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ESP_VISION_RUNTIME_MAX_STAGES 8
#define ESP_VISION_RUNTIME_MAX_MODELS 16
#define ESP_VISION_RUNTIME_MAX_CALLS 64
#define ESP_VISION_RUNTIME_NO_STAGE (-1)

typedef uint64_t esp_vision_request_id_t;

typedef enum {
    ESP_VISION_RUN_OK = 0,
    ESP_VISION_RUN_BUSY,
    ESP_VISION_RUN_INVALID,
    ESP_VISION_RUN_NO_MEMORY,
    ESP_VISION_RUN_NOT_READY,
    ESP_VISION_RUN_UNSUPPORTED,
    ESP_VISION_RUN_FAILED,
    ESP_VISION_RUN_CANCELLED,
    ESP_VISION_RUN_PARTIAL,
} esp_vision_run_status_t;

typedef enum {
    ESP_VISION_INPUT_RGB565,
    ESP_VISION_INPUT_GRAY8,
    ESP_VISION_INPUT_TENSORS,
} esp_vision_input_kind_t;

typedef struct {
    float x, y, width, height;
} esp_vision_region_t;

/**
 * @brief A tensor descriptor refers into the borrowed input data block.
 */
typedef struct {
    uint32_t offset, bytes;
    int32_t shape[4];
    uint8_t rank, dtype;
    float scale;
    int32_t zero_point;
} esp_vision_tensor_view_t;

typedef struct {
    const void *data;
    /**
     * @brief Image span covers (height - 1) * stride plus the last row's pixels;
     * unused padding after the final row need not be present.
     */
    size_t bytes;
    esp_vision_input_kind_t kind;
    uint32_t width, height, stride;
    const esp_vision_tensor_view_t *tensors;
    size_t tensor_count;
    uint64_t timestamp_us;
    /**
     * @brief Nonzero only when borrowing storage whose lifetime depends on this
     * runtime's attached source. Independent copies use zero.
     */
    uint32_t source_epoch;
    bool has_seed;
    esp_vision_region_t seed;
    /**
     * @brief Ends this runtime's borrow exactly once, outside its lock. It may run
     * before submit/offer returns. Other consumers (including LCD/DMA) may
     * still borrow the storage: its final owner alone decides safe reuse.
     * A successful asynchronous handoff must retain its owner independently;
     * source-owned obligations not handed off remain part of quiescent().
     * NULL is allowed only when the owner independently keeps all borrowed
     * data/descriptors/context alive through stop (for example static input).
     */
    void (*release)(void *context);
    void *release_context;
} esp_vision_input_t;

typedef enum {
    ESP_VISION_RESULT_DETECTIONS,
    ESP_VISION_RESULT_CLASSIFICATION,
    ESP_VISION_RESULT_POSE,
    ESP_VISION_RESULT_TRACKING,
    ESP_VISION_RESULT_TEXT_REGIONS,
    ESP_VISION_RESULT_TEXT,
    ESP_VISION_RESULT_TENSORS,
} esp_vision_result_kind_t;

typedef struct {
    esp_vision_region_t region;
    float score;
    int32_t category;
} esp_vision_detection_t;

typedef struct {
    esp_vision_detection_t detection;
    float keypoints[17][2];
    uint32_t keypoint_count;
} esp_vision_pose_result_t;

typedef struct {
    float score;
    char label[96];
} esp_vision_classification_result_t;

/**
 * @brief Followed by bytes UTF-8 payload bytes within the same output buffer.
 */
typedef struct {
    float score;
    uint32_t bytes;
} esp_vision_text_result_t;

typedef struct {
    uint8_t *data;
    size_t capacity, bytes;
    uint32_t count;
    esp_vision_result_kind_t kind;
    bool truncated;
} esp_vision_output_t;

typedef struct {
    float score, nms;
    uint32_t topk;
} esp_vision_model_parameters_t;

typedef struct {
    // Bit N accepts esp_vision_input_kind_t N. This is immutable while loaded.
    uint32_t input_kinds;
    esp_vision_result_kind_t result_kind;
} esp_vision_model_contract_t;

/**
 * @brief Model hooks invoked by the executor.
 *
 * All operations run on the executor, except definition copying at registration.
 * Every initialize/run return ends all access to the borrowed input. Operations
 * must not retain input/output pointers or start asynchronous accesses to them.
 * run preserves output.data/capacity and writes the declared result layout.
 * A successful stateless load may use NULL; it still acquires cleanup duties.
 * load may return a non-NULL partial instance on failure: unload must accept it.
 * unload clears *model only on success; failure retains cleanup responsibility.
 * reset must release state resources before returning OK. Failure retains state
 * for a later stop retry; neither the state nor its model can be discarded.
 */
typedef struct {
    esp_vision_run_status_t (*load)(const void *config, size_t config_size, void **model);
    esp_vision_run_status_t (*unload)(void **model);
    size_t (*state_size)(void *model);
    esp_vision_run_status_t (*initialize)(void *model, void *state,
                                          const esp_vision_input_t *input,
                                          const esp_vision_region_t *seed);
    esp_vision_run_status_t (*run)(void *model, void *state,
                                   const esp_vision_input_t *input,
                                   const esp_vision_region_t *region,
                                   const esp_vision_model_parameters_t *parameters,
                                   esp_vision_output_t *output);
    esp_vision_run_status_t (*reset)(void *model, void *state);
    esp_vision_model_contract_t (*contract)(void *model);
} esp_vision_model_operations_t;

typedef struct {
    uint32_t model;
    int input_stage;
    uint16_t max_targets;
    size_t output_bytes;
    esp_vision_model_parameters_t parameters;
    /**
     * @brief NULL: root input once, or select detections from the preceding stage.
     * Return false when target_index is exhausted; this function is native C.
     */
    bool (*select)(const esp_vision_output_t *parent, uint32_t target_index,
                   esp_vision_region_t *region, void *context);
    void *select_context;
    bool continue_on_error;
    bool filter_category;
    int32_t category;
} esp_vision_runtime_stage_t;

typedef struct {
    size_t stage_count;
    esp_vision_runtime_stage_t stages[ESP_VISION_RUNTIME_MAX_STAGES];
} esp_vision_runtime_plan_t;

typedef struct {
    /**
     * @brief start must return only after the source is ready. It must not wait for
     * this runtime's executor. The source can offer frames after start returns.
     */
    esp_vision_run_status_t (*start)(void *context, uint32_t epoch);
    void (*stop)(void *context);
    /**
     * @brief Includes producer exit and all obligations still owned by this source,
     * including driver returns. An independently retained owner may outlive
     * stop only after actual responsibility transfer; an outstanding source
     * callback/context access is not such a transfer. Must progress without
     * the task synchronously waiting for start/stop or application dispatch.
     * Without this hook, stop must complete source obligations synchronously.
     */
    bool (*quiescent)(void *context);
    void *context;
} esp_vision_runtime_source_t;

typedef struct {
    uint16_t stage, target;
    esp_vision_run_status_t status;
    esp_vision_output_t output;
} esp_vision_stage_result_t;

typedef enum {
    ESP_VISION_COMPLETION_SUBMIT,
    ESP_VISION_COMPLETION_OFFER,
} esp_vision_completion_origin_t;

typedef struct {
    esp_vision_request_id_t id;
    esp_vision_run_status_t status;
    // Binding epoch is independent of source_epoch (zero for independent input).
    uint32_t epoch;
    esp_vision_completion_origin_t origin;
    // A cancelled/failed job may also retain state needing stop/cleanup retry.
    esp_vision_run_status_t cleanup_status;
    uint32_t source_epoch;
    uint64_t timestamp_us;
    void *cookie;
    size_t call_count;
    const esp_vision_stage_result_t *calls;
    uint32_t completed_stages, skipped_stages, failed_stages, unready_stages;
    uint32_t needs_init;
} esp_vision_runtime_completion_t;

typedef struct {
    size_t queue_depth;
    size_t completion_count;
    size_t max_calls;
    size_t result_bytes;
    size_t state_bytes;
} esp_vision_runtime_config_t;

#ifdef __cplusplus
}
#endif
