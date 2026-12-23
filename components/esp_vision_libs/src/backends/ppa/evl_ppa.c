/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_fill.h"
#include "evl_ppa.h"
#include "evl_resource.h"

#include <stdatomic.h>

#include "sdkconfig.h"
#include "driver/ppa.h"
#include "esp_cache.h"
#if CONFIG_ESP_VISION_LIBS_PPA_SRM
#include "hal/efuse_hal.h"
#endif
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_private/esp_cache_private.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

enum {
    PPA_ACTIVE = 1U << 0,
    CAMERA_RESERVED = 1U << 1,
    CAMERA_UNCERTAIN = 1U << 2,
    MIN_PPA_BYTES = 64 * 1024,
    P4_FILL_MIN = 384 * 1024,
    P4_GRAY_PAIR_MIN = 320 * 1024,
    P4_BLEND_MIN = 384 * 1024,
    P4_OPAQUE_COPY_MIN = 256 * 1024,
    /* P4X-EYE firmware with 250 MHz PSRAM still benefits from QVGA
     * SRM row copies. The 200 MHz native profile favors PIE there. */
#if CONFIG_SPIRAM_SPEED == 250
    P4_ROW_COPY_MIN = 128 * 1024,
#else
    P4_ROW_COPY_MIN = 256 * 1024,
#endif
    MAX_PICTURE_DIMENSION = (1U << 14) - 1,
};

/* Blocking DMA must also hand the destination back to the CPU. On P4X-EYE
 * small fills and straight row copies lose to cache-resident CPU stores.
 * Mirroring across columns and transposition still benefit at QVGA. */
static bool ppa_p4_policy(void)
{
#if CONFIG_IDF_TARGET_ESP32P4
    return true;
#else
    return false;
#endif
}

static bool ppa_large_enough(size_t bytes, size_t p4_min)
{
    return bytes >= (ppa_p4_policy() ? p4_min : MIN_PPA_BYTES);
}

static atomic_uint s_users;
/* Only the active operation keeps a driver client. Both active transactions
 * and changes of owner/type are serialized with camera reservation. */
static ppa_client_handle_t s_client;
static ppa_operation_t s_operation;
static TaskHandle_t s_owner;

static bool release_client(void)
{
    if (s_client && ppa_unregister_client(s_client) != ESP_OK) {
        return false;
    }
    s_client = NULL;
    return true;
}

void evl_ppa_camera_reserve(void)
{
    /* Publish the reservation before waiting, so no new Libs transaction can start. */
    atomic_fetch_or_explicit(&s_users, CAMERA_RESERVED, memory_order_acq_rel);
    while (atomic_load_explicit(&s_users, memory_order_acquire) & PPA_ACTIVE) {
        vTaskDelay(1);
    }

    /* Return the optional driver's resources even when the client was idle. */
    if (!release_client()) {
        atomic_fetch_or_explicit(&s_users, CAMERA_UNCERTAIN, memory_order_release);
    }
}

void evl_ppa_camera_release(bool stopped)
{
    if (stopped) {
        atomic_fetch_and_explicit(&s_users, ~((unsigned)CAMERA_RESERVED), memory_order_release);
    } else {
        /* Other boards discard some teardown handles on error. Keep using
         * software until reboot when the driver ownership is uncertain. */
        atomic_fetch_or_explicit(&s_users, CAMERA_UNCERTAIN, memory_order_release);
    }
}

static bool ppa_available(void)
{
    return !atomic_load_explicit(&s_users, memory_order_relaxed) &&
           !xPortInIsrContext() && xPortCanYield();
}

static void ppa_release(void)
{
    atomic_fetch_and_explicit(&s_users, ~((unsigned)PPA_ACTIVE), memory_order_release);
}

static ppa_client_handle_t ppa_claim(esp_vision_libs_context_t context, ppa_operation_t operation)
{
    unsigned idle = 0;
    if (!atomic_compare_exchange_strong_explicit(&s_users, &idle, PPA_ACTIVE,
                                                 memory_order_acq_rel, memory_order_relaxed)) {
        return NULL;
    }

    const TaskHandle_t owner = xTaskGetCurrentTaskHandle();
    if (s_client && (s_operation != operation || s_owner != owner) && !release_client()) {
        ppa_release();
        return NULL;
    }
    /* ESP-IDF owns the driver's client resources outside the Libs context. */
    if (context) {
        evl_context_accounting_incomplete(context);
    }
    const ppa_client_config_t config = {.oper_type = operation, .max_pending_trans_num = 1};
    if (!s_client && ppa_register_client(&config, &s_client) != ESP_OK) {
        ppa_release();
        return NULL;
    }
    s_owner = owner;
    s_operation = operation;

    /* The camera may have announced startup while setting up the client. */
    if (atomic_load_explicit(&s_users, memory_order_acquire) & CAMERA_RESERVED) {
        ppa_release();
        return NULL;
    }
    return s_client;
}

static esp_vision_libs_status_t ppa_finish(esp_err_t submitted, uint8_t *output,
                                           size_t start, size_t end, size_t alignment)
{
    /* These blocking IDF drivers reject errors before starting DMA. */
    esp_vision_libs_status_t status = ESP_VISION_LIBS_UNSUPPORTED;
    if (submitted == ESP_OK) {
        const size_t sync_start = start - start % alignment;
        const size_t sync_end = (end + alignment - 1) / alignment * alignment;
        const esp_err_t synced = esp_cache_msync(output + sync_start,
                                                 sync_end - sync_start, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
        /* DMA has written to the destination; a later failure cannot fall back. */
        status = synced == ESP_OK ? ESP_VISION_LIBS_OK : ESP_VISION_LIBS_BACKEND_ERROR;
    }
    ppa_release();
    return status;
}

static bool dma_picture(const void *data, size_t capacity, uint32_t width, uint32_t height,
                        size_t stride, size_t pixel_bytes)
{
    /* The driver represents strides using picture width. Admit complete
     * tight rows with aligned transaction boundaries inside DMA-visible PSRAM. */
    const size_t row = (size_t)width * pixel_bytes;
    const size_t bytes = row * height;
    return width && height && width <= MAX_PICTURE_DIMENSION && height <= MAX_PICTURE_DIMENSION &&
           stride == row && bytes <= capacity && esp_ptr_dma_ext_capable(data) &&
           esp_ptr_dma_ext_capable((const uint8_t *)data + bytes - 1);
}

static bool aligned_output(const esp_vision_libs_image_buffer_t *out, size_t *alignment)
{
    return esp_cache_get_alignment(MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA, alignment) == ESP_OK &&
           *alignment && !((uintptr_t)out->data % *alignment) &&
           !((out->stride_bytes * out->height) % *alignment);
}

#if CONFIG_ESP_VISION_LIBS_PPA_FILL
static bool fill_config(const esp_vision_libs_image_buffer_t *image,
                        const esp_vision_libs_rect_t *rect, uint32_t pixel,
                        ppa_fill_oper_config_t *config, size_t *alignment)
{
    if (image->format != ESP_VISION_LIBS_GRAY8 && image->format != ESP_VISION_LIBS_RGB565_LE) {
        return false;
    }
    bool rgb565 = image->format == ESP_VISION_LIBS_RGB565_LE;
    const size_t pixel_bytes = rgb565 ? 2 : 1;
    if (!dma_picture(image->data, image->capacity_bytes, image->width, image->height,
                     image->stride_bytes, pixel_bytes)) {
        return false;
    }

    const int64_t left = rect && rect->x > 0 ? rect->x : 0;
    const int64_t top = rect && rect->y > 0 ? rect->y : 0;
    const int64_t right = rect ? (int64_t)rect->x + rect->width : image->width;
    const int64_t bottom = rect ? (int64_t)rect->y + rect->height : image->height;
    const int64_t x_end = right < image->width ? right : image->width;
    const int64_t y_end = bottom < image->height ? bottom : image->height;
    if (x_end <= left || y_end <= top ||
            !ppa_large_enough((size_t)(x_end - left) * (size_t)(y_end - top) * pixel_bytes,
                              rgb565 ? P4_FILL_MIN : P4_GRAY_PAIR_MIN)) {
        return false;
    }

    /* A uniform pair of gray bytes is exactly one RGB565 word. Halving
     * the PPA pixel count keeps the byte stride and cache window unchanged.
     * Never widen a clipped edge to cover a neighboring pixel. */
    const bool pairs = ppa_p4_policy() && !rgb565;
    if (pairs) {
        if ((image->width | left | x_end) & 1) {
            return false;
        }
        pixel = (uint8_t)pixel * UINT32_C(0x0101);
        rgb565 = true;
    }
    const unsigned divisor = pairs ? 2 : 1;
    const size_t picture_bytes = image->stride_bytes * image->height;
    if (!aligned_output(image, alignment)) {
        return false;
    }

    *config = (ppa_fill_oper_config_t) {
        .out = {
            .buffer = image->data,
            .buffer_size = picture_bytes,
            .pic_w = image->width / divisor,
            .pic_h = image->height,
            .block_offset_x = left / divisor,
            .block_offset_y = top,
            .fill_cm = rgb565 ? PPA_FILL_COLOR_MODE_RGB565 : PPA_FILL_COLOR_MODE_GRAY8,
        },
        .fill_block_w = (x_end - left) / divisor,
        .fill_block_h = y_end - top,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    if (rgb565) {
        /* The fixed-color register takes ARGB8888 and the output packer
         * truncates each component to RGB565. Restore the significant bits
         * of the already quantized Libs pixel before passing it to IDF. */
        config->fill_argb_color = (color_pixel_argb8888_data_t) {
            .a = 255,
            .r = ((pixel >> 11) & 31U) << 3,
            .g = ((pixel >> 5) & 63U) << 2,
            .b = (pixel & 31U) << 3,
        };
    } else {
        config->fill_gray8_color.gray = (uint8_t)pixel;
    }
    return true;
}

esp_vision_libs_status_t EVL_FILL_HOT evl_ppa_try_fill(esp_vision_libs_context_t context,
                                                       esp_vision_libs_image_buffer_t *image,
                                                       const esp_vision_libs_rect_t *rect, uint32_t pixel)
{
    /* The clipped write cannot exceed the entire destination. */
    const size_t minimum = image->format == ESP_VISION_LIBS_RGB565_LE ? P4_FILL_MIN : P4_GRAY_PAIR_MIN;
    if (ppa_p4_policy() && image->capacity_bytes < minimum) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    ppa_fill_oper_config_t config;
    size_t alignment;
    if (!ppa_available() || !fill_config(image, rect, pixel, &config, &alignment)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    ppa_client_handle_t client = ppa_claim(context, PPA_OPERATION_FILL);
    if (!client) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const size_t first = config.out.block_offset_y * image->stride_bytes;
    const size_t end = first + config.fill_block_h * image->stride_bytes;
    return ppa_finish(ppa_do_fill(client, &config), image->data, first, end, alignment);
}
#endif

#if CONFIG_ESP_VISION_LIBS_PPA_SRM
esp_vision_libs_status_t evl_ppa_try_srm(
    esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi, const esp_vision_libs_transform_config_t *orientation,
    esp_vision_libs_image_buffer_t *destination)
{
    if (!ppa_available() || efuse_hal_flash_encryption_enabled() ||
            source->format != destination->format ||
            (source->format != ESP_VISION_LIBS_GRAY8 && source->format != ESP_VISION_LIBS_RGB565_LE)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const bool rgb565 = source->format == ESP_VISION_LIBS_RGB565_LE;
    const size_t pixel_bytes = rgb565 ? 2 : 1;
    const uint32_t width = roi ? (uint32_t)roi->width : source->width;
    const uint32_t height = roi ? (uint32_t)roi->height : source->height;
    const uint32_t x = roi ? (uint32_t)roi->x : 0, y = roi ? (uint32_t)roi->y : 0;
    size_t alignment;
    const bool row_copy = !orientation || (!orientation->mirror_x && !orientation->transpose);
    if (!ppa_large_enough((size_t)width * height * pixel_bytes, row_copy ? P4_ROW_COPY_MIN : MIN_PPA_BYTES) ||
            !dma_picture(source->data, source->size_bytes, source->width, source->height,
                         source->stride_bytes, pixel_bytes) ||
            !dma_picture(destination->data, destination->capacity_bytes, destination->width,
                         destination->height, destination->stride_bytes, pixel_bytes) ||
            (((uintptr_t)source->data | x * pixel_bytes | width * pixel_bytes |
              source->stride_bytes | destination->stride_bytes) & 15U) ||
            !aligned_output(destination, &alignment)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }

    const ppa_srm_color_mode_t mode = rgb565 ? PPA_SRM_COLOR_MODE_RGB565 : PPA_SRM_COLOR_MODE_GRAY8;
    ppa_srm_oper_config_t config = {
        .in = {
            .buffer = source->data, .pic_w = source->width, .pic_h = source->height, .srm_cm = mode,
            .block_offset_x = x, .block_offset_y = y, .block_w = width, .block_h = height,
        },
        .out = {
            .buffer = destination->data, .buffer_size = destination->stride_bytes * destination->height,
            .pic_w = destination->width, .pic_h = destination->height, .srm_cm = mode,
        },
        .scale_x = 1, .scale_y = 1,
        .rotation_angle = PPA_SRM_ROTATION_ANGLE_0,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    const bool mx = orientation && orientation->mirror_x;
    const bool my = orientation && orientation->mirror_y;
    if (orientation && orientation->transpose) {
        /* IDF PPA applies output-axis mirrors after CCW rotation. At 90°,
         * source-local (W-1-y,x) gives Libs' transpose plus source X mirror. */
        if (!mx && my) {
            config.rotation_angle = PPA_SRM_ROTATION_ANGLE_270;
        } else {
            config.rotation_angle = PPA_SRM_ROTATION_ANGLE_90;
            config.mirror_x = my;
            config.mirror_y = !mx;
        }
    } else if (mx && my) {
        config.rotation_angle = PPA_SRM_ROTATION_ANGLE_180;
    } else {
        config.mirror_x = mx;
        config.mirror_y = my;
    }

    ppa_client_handle_t client = ppa_claim(context, PPA_OPERATION_SRM);
    if (!client) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    return ppa_finish(ppa_do_scale_rotate_mirror(client, &config), destination->data,
                      0, config.out.buffer_size, alignment);
}
#endif

#if CONFIG_ESP_VISION_LIBS_PPA_BLEND
esp_vision_libs_status_t evl_ppa_try_blend(
    esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *source,
    esp_vision_libs_image_buffer_t *destination, uint32_t source_x, uint32_t source_y,
    uint32_t destination_x, uint32_t destination_y, uint32_t width, uint32_t height)
{
#if CONFIG_ESP_VISION_LIBS_PPA_SRM
    /* Full opaque copies do not need a background read. Never use SRM for
     * partial output: its pre-DMA invalidation covers complete rows. */
    if (ppa_p4_policy() && !destination_x && !destination_y &&
            destination->width == width && destination->height == height &&
            source->format == ESP_VISION_LIBS_RGB565_LE && !efuse_hal_flash_encryption_enabled()) {
        /* At QVGA the contiguous PIE copy also beats SRM on 250 MHz PSRAM. */
        if ((size_t)width * height * 2 < P4_OPAQUE_COPY_MIN) {
            return ESP_VISION_LIBS_UNSUPPORTED;
        }
        const esp_vision_libs_rect_t roi = {source_x, source_y, width, height};
        return evl_ppa_try_srm(context, source, &roi, NULL, destination);
    }
#endif
    const size_t pixel_bytes = 2;
    size_t alignment;
    if (!ppa_available() || source->format != ESP_VISION_LIBS_RGB565_LE ||
            destination->format != ESP_VISION_LIBS_RGB565_LE ||
            !ppa_large_enough((size_t)width * height * pixel_bytes, P4_BLEND_MIN) ||
            !dma_picture(source->data, source->size_bytes, source->width, source->height,
                         source->stride_bytes, pixel_bytes) ||
            !dma_picture(destination->data, destination->capacity_bytes, destination->width,
                         destination->height, destination->stride_bytes, pixel_bytes) ||
            (((uintptr_t)source->data | source->stride_bytes | destination->stride_bytes |
              source_x * pixel_bytes | destination_x * pixel_bytes | width * pixel_bytes) & 15U) ||
            !aligned_output(destination, &alignment)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }

    /* Native RGB565 carries implicit alpha=255. IDF guarantees this makes the
     * output identical to the foreground and permits the background/output
     * to share a buffer. Driver cache writeback of BG preserves nearby pixels. */
    const ppa_blend_oper_config_t config = {
        .in_bg = {
            .buffer = destination->data, .pic_w = destination->width, .pic_h = destination->height,
            .block_offset_x = destination_x, .block_offset_y = destination_y,
            .block_w = width, .block_h = height, .blend_cm = PPA_BLEND_COLOR_MODE_RGB565,
        },
        .in_fg = {
            .buffer = source->data, .pic_w = source->width, .pic_h = source->height,
            .block_offset_x = source_x, .block_offset_y = source_y,
            .block_w = width, .block_h = height, .blend_cm = PPA_BLEND_COLOR_MODE_RGB565,
        },
        .out = {
            .buffer = destination->data, .buffer_size = destination->stride_bytes * destination->height,
            .pic_w = destination->width, .pic_h = destination->height,
            .block_offset_x = destination_x, .block_offset_y = destination_y, .blend_cm = PPA_BLEND_COLOR_MODE_RGB565,
        },
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    ppa_client_handle_t client = ppa_claim(context, PPA_OPERATION_BLEND);
    if (!client) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const size_t first = destination_y * destination->stride_bytes;
    const size_t end = first + height * destination->stride_bytes;
    return ppa_finish(ppa_do_blend(client, &config), destination->data, first, end, alignment);
}
#endif
