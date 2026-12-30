/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef ESP_VISION_DISPLAY_MEDIA_H
#define ESP_VISION_DISPLAY_MEDIA_H

#include "esp_vision_libs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ESP_VISION_DISPLAY_MEDIA_API_VERSION 1U
#define ESP_VISION_DISPLAY_MEDIA_DEFAULT_STACK_BYTES 4096U
#define ESP_VISION_DISPLAY_MEDIA_MIN_STACK_BYTES 4096U
#define ESP_VISION_DISPLAY_MEDIA_MAX_STACK_BYTES 32768U
#define ESP_VISION_DISPLAY_MEDIA_DEFAULT_PRIORITY 1U
#define ESP_VISION_DISPLAY_MEDIA_WAIT_FOREVER UINT32_MAX

typedef struct esp_vision_display_media_frame_pool *esp_vision_display_media_frame_pool_t;
typedef struct esp_vision_display_media_executor *esp_vision_display_media_executor_t;
typedef uint64_t esp_vision_display_media_ticket_t;
typedef uint64_t esp_vision_display_media_recovery_id_t;

/* A lease is a move-only C token. Copy it only through frame_lease_retain().
 * Successful release/submit/ack operations clear the token they consume. */
typedef struct {
    esp_vision_display_media_frame_pool_t pool;
    uint32_t slot_index;
    uint32_t lease_index;
    uint64_t slot_generation;
    uint64_t lease_generation;
} esp_vision_display_media_frame_lease_t;

typedef enum {
    ESP_VISION_DISPLAY_MEDIA_MEMORY_INTERNAL = 0,
    ESP_VISION_DISPLAY_MEDIA_MEMORY_PSRAM = 1,
} esp_vision_display_media_memory_t;

typedef struct {
    size_t size;
    uint32_t version;
    uint32_t frame_count;      /* 1..32 fixed slots. */
    uint32_t max_leases;       /* frame_count..1024 fixed lease records. */
    uint32_t width;            /* 1..32767 pixels. */
    uint32_t height;           /* 1..32767 pixels. */
    size_t stride_bytes;       /* Zero selects the minimum aligned row size. */
    size_t row_alignment;      /* Power of two up to 4096; zero selects 16. */
    size_t buffer_alignment;   /* Power of two up to 4096; zero selects 16. */
    esp_vision_libs_pixel_format_t format;
    esp_vision_display_media_memory_t memory;
    bool dma_capable;           /* Request MALLOC_CAP_DMA; create may fail if unavailable. */
} esp_vision_display_media_frame_pool_config_t;

#define ESP_VISION_DISPLAY_MEDIA_FRAME_POOL_CONFIG_INIT { \
    sizeof(esp_vision_display_media_frame_pool_config_t), \
    ESP_VISION_DISPLAY_MEDIA_API_VERSION, 0, 0, 0, 0, 0, 16, 16, \
    ESP_VISION_LIBS_RGB565_LE, ESP_VISION_DISPLAY_MEDIA_MEMORY_PSRAM, false \
}

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t frame_count;
    uint32_t active_leases;
    size_t stride_bytes;
    size_t frame_storage_bytes;
    esp_vision_libs_pixel_format_t format;
    esp_vision_display_media_memory_t memory;
    bool dma_capable;
} esp_vision_display_media_frame_pool_info_t;

typedef struct {
    int32_t configured_core;
    int32_t worker_core;
    uint32_t task_stack_bytes;
    uint32_t stack_high_water_bytes;
    uint32_t task_priority;
    bool job_active;
    bool job_quarantined;
} esp_vision_display_media_executor_info_t;

/* Pools allocate all slots and lease records at create time. Acquire returns
 * an exclusive writable lease. A slot becomes writable again only after every
 * retained lease has been released. Serialize pool destruction with all other
 * operations on that pool. */
esp_vision_libs_status_t esp_vision_display_media_frame_pool_create(
    const esp_vision_display_media_frame_pool_config_t *config,
    esp_vision_display_media_frame_pool_t *out);
esp_vision_libs_status_t esp_vision_display_media_frame_pool_get_info(
    esp_vision_display_media_frame_pool_t pool,
    esp_vision_display_media_frame_pool_info_t *out);
/* Initialize out tokens to all zero before acquire/retain; initialize an
 * optional ack out_lease the same way. Successful token moves clear sources. */
esp_vision_libs_status_t esp_vision_display_media_frame_pool_acquire(
    esp_vision_display_media_frame_pool_t pool,
    uint32_t timeout_ms,
    esp_vision_display_media_frame_lease_t *out);
/* A timeout returns ESP_VISION_LIBS_BUSY. No allocation occurs on acquire. */
esp_vision_libs_status_t esp_vision_display_media_frame_lease_get_buffer(
    esp_vision_display_media_frame_lease_t *lease,
    esp_vision_libs_image_buffer_t *out);
/* Seal ends write ownership. Any mutable pointer previously returned by
 * get_buffer must no longer be used to write after sealing, retaining,
 * submitting, or releasing the lease. */
esp_vision_libs_status_t esp_vision_display_media_frame_lease_seal(
    esp_vision_display_media_frame_lease_t *lease);
/* Retain and get_view accept sealed leases only. The view remains valid while
 * its particular lease is held and becomes invalid when that lease is released. */
esp_vision_libs_status_t esp_vision_display_media_frame_lease_retain(
    const esp_vision_display_media_frame_lease_t *lease,
    esp_vision_display_media_frame_lease_t *out);
esp_vision_libs_status_t esp_vision_display_media_frame_lease_get_view(
    const esp_vision_display_media_frame_lease_t *lease,
    esp_vision_libs_image_view_t *out);
esp_vision_libs_status_t esp_vision_display_media_frame_lease_release(
    esp_vision_display_media_frame_lease_t *lease);
/* Destroy returns BUSY and leaves the pool intact while any lease is held.
 * Serialize destruction against all other calls; set the caller's handle to
 * NULL after an OK result. */
esp_vision_libs_status_t esp_vision_display_media_frame_pool_destroy(
    esp_vision_display_media_frame_pool_t pool);

/* Both callbacks run serially on the executor worker and must initialize
 * quiescent on every return. The image_buffer descriptor is valid only during
 * the callback. Its data storage remains pinned by the executor until ack;
 * a driver may retain the data pointer only while quiescent is false. true
 * means the driver has stopped reading the frame. A false result quarantines
 * the lease until a later recovery callback proves it safe to release.
 * Recovery results never replace the original presentation result. The callback
 * context must remain valid until executor destruction completes. A callback
 * must not wait on its own executor. */
typedef esp_vision_libs_status_t (*esp_vision_display_media_present_fn)(
    void *context,
    esp_vision_libs_image_buffer_t *frame,
    bool *quiescent);
typedef esp_vision_libs_status_t (*esp_vision_display_media_recover_fn)(
    void *context,
    esp_vision_libs_image_buffer_t *frame,
    bool *quiescent);

typedef struct {
    size_t size;
    uint32_t version;
    int32_t core_id;          /* 0..CONFIG_FREERTOS_NUMBER_OF_CORES-1. */
    uint32_t task_stack_bytes; /* Zero selects 4096 bytes; range 4096..32768. */
    uint32_t task_priority;    /* Zero selects IDLE+1; otherwise 1..max-1. */
    esp_vision_display_media_present_fn present; /* Required. */
    esp_vision_display_media_recover_fn recover; /* Required to recover quarantine. */
    void *context;
} esp_vision_display_media_executor_config_t;

#define ESP_VISION_DISPLAY_MEDIA_EXECUTOR_CONFIG_INIT { \
    sizeof(esp_vision_display_media_executor_config_t), \
    ESP_VISION_DISPLAY_MEDIA_API_VERSION, 0, \
    ESP_VISION_DISPLAY_MEDIA_DEFAULT_STACK_BYTES, 0, NULL, NULL, NULL \
}

esp_vision_libs_status_t esp_vision_display_media_executor_create(
    const esp_vision_display_media_executor_config_t *config,
    esp_vision_display_media_executor_t *out);
/* There is one job credit. It remains occupied through completion/quarantine
 * until ack. Submit accepts sealed leases with exactly one reference and
 * transfers ownership on success; on failure the caller retains its lease.
 * The caller's old lease and view are invalid after successful transfer. */
esp_vision_libs_status_t esp_vision_display_media_executor_submit(
    esp_vision_display_media_executor_t executor,
    esp_vision_display_media_frame_lease_t *lease,
    esp_vision_display_media_ticket_t *out_ticket);
/* Wait only observes the original present result and quiescence. Recovery
 * results are available only through wait_recovery. Timeout returns BUSY and
 * does not alter the job. Result outputs are independent of API return status. */
esp_vision_libs_status_t esp_vision_display_media_executor_wait(
    esp_vision_display_media_executor_t executor,
    esp_vision_display_media_ticket_t ticket,
    uint32_t timeout_ms,
    esp_vision_libs_status_t *result_status,
    bool *quiescent);
/* Borrow a successful, quiescent frame until its owner acknowledges the
 * ticket. The owner must serialize use of this view with acknowledgement. */
esp_vision_libs_status_t esp_vision_display_media_executor_get_view(
    esp_vision_display_media_executor_t executor,
    esp_vision_display_media_ticket_t ticket,
    esp_vision_libs_image_view_t *out);
/* Recovery is an explicit one-shot request. A wait timeout never repeats it;
 * after a non-quiescent recovery result the caller may request another attempt. */
esp_vision_libs_status_t esp_vision_display_media_executor_recover(
    esp_vision_display_media_executor_t executor,
    esp_vision_display_media_ticket_t ticket,
    esp_vision_display_media_recovery_id_t *out_recovery_id);
esp_vision_libs_status_t esp_vision_display_media_executor_wait_recovery(
    esp_vision_display_media_executor_t executor,
    esp_vision_display_media_ticket_t ticket,
    esp_vision_display_media_recovery_id_t recovery_id,
    uint32_t timeout_ms,
    esp_vision_libs_status_t *result_status,
    bool *quiescent);
/* Any quiescent completed job, including one whose present status is an
 * error, may return its sealed frame through out_lease. NULL releases it. */
esp_vision_libs_status_t esp_vision_display_media_executor_ack(
    esp_vision_display_media_executor_t executor,
    esp_vision_display_media_ticket_t ticket,
    esp_vision_display_media_frame_lease_t *out_lease);
/* The worker is pinned to core_id at creation. Rebind creates and verifies a
 * replacement before destroying the idle worker; failure keeps the old worker.
 * Serialize rebind/destroy with all other calls on that executor. */
esp_vision_libs_status_t esp_vision_display_media_executor_get_core(
    esp_vision_display_media_executor_t executor,
    int32_t *configured_core,
    int32_t *worker_core); /* worker_core is the last observed executing core. */
esp_vision_libs_status_t esp_vision_display_media_executor_get_info(
    esp_vision_display_media_executor_t executor,
    esp_vision_display_media_executor_info_t *out);
esp_vision_libs_status_t esp_vision_display_media_executor_rebind_core(
    esp_vision_display_media_executor_t *executor,
    int32_t core_id);
/* Destroy never waits for the worker. BUSY with an unacknowledged ticket does
 * not request shutdown and leaves the executor usable for recovery/ack. BUSY
 * without a ticket means worker shutdown was requested; keep the handle and
 * only retry destroy. OK destroys the object; set the caller's handle to NULL. */
esp_vision_libs_status_t esp_vision_display_media_executor_destroy(
    esp_vision_display_media_executor_t executor);

#ifdef __cplusplus
}
#endif
#endif /* ESP_VISION_DISPLAY_MEDIA_H */
