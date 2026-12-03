/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "barcode_backend.hpp"
#include "evl_image.h"
#include "validation_core.h"

#include "Barcode.h"
#include "BarcodeFormat.h"
#include "ImageView.h"
#include "ReadBarcode.h"
#include "ReaderOptions.h"
#include <algorithm>
#include <atomic>
#include <climits>
#include <cstring>
#include <new>

#ifdef EVL_BARCODE_TEST_HOOKS
extern "C" void evl_barcode_test_locked(void);
#endif

namespace {
std::atomic_flag barcode_busy = ATOMIC_FLAG_INIT;
esp_vision_libs_barcode_type_t barcode_type(ZXing::BarcodeFormat format)
{
    switch (format) {
    case ZXing::BarcodeFormat::EAN8:
        return ESP_VISION_LIBS_BAR_EAN8;
    case ZXing::BarcodeFormat::UPCE:
        return ESP_VISION_LIBS_BAR_UPCE;
    case ZXing::BarcodeFormat::UPCA:
        return ESP_VISION_LIBS_BAR_UPCA;
    case ZXing::BarcodeFormat::EAN13:
        return ESP_VISION_LIBS_BAR_EAN13;
    case ZXing::BarcodeFormat::ISBN:
        return ESP_VISION_LIBS_BAR_ISBN13;
    case ZXing::BarcodeFormat::Code128:
        return ESP_VISION_LIBS_BAR_CODE128;
    default:
        return ESP_VISION_LIBS_BAR_UNKNOWN;
    }
}
esp_vision_libs_status_t read_barcodes(esp_vision_libs_context_t context,
                                       const esp_vision_libs_image_view_t *image,
                                       esp_vision_libs_rect_t roi,
                                       const esp_vision_libs_codes_config_t *config,
                                       esp_vision_libs_barcode_buffer_t *out,
                                       esp_vision_libs_bytes_buffer_t *payload,
                                       evl_feature_reservation_t *reservation)
{
    const uint8_t *gray;
    size_t stride = image->stride_bytes;
    if (reservation && image->format == ESP_VISION_LIBS_GRAY8 &&
            stride <= static_cast<size_t>(INT_MAX / roi.height)) {
        gray = static_cast<const uint8_t *>(image->data) + static_cast<size_t>(roi.y) * stride + roi.x;
    } else {
        if (roi.width > INT_MAX / roi.height) {
            return ESP_VISION_LIBS_UNSUPPORTED;
        }
        void *scratch = nullptr;
        stride = roi.width;
        const size_t bytes = stride * roi.height;
        const auto pool = evl_workspace_reserved(context, EVL_POOL_PSRAM) ? EVL_POOL_PSRAM : EVL_POOL_INTERNAL;
        const auto status = evl_workspace_alloc(context, pool, bytes, 1, &scratch);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
        auto *packed = static_cast<uint8_t *>(scratch);
        for (int y = 0; y < roi.height; ++y) {
            for (int x = 0; x < roi.width; ++x) {
                float rgb[3];
                evl_image_read_rgb(image, roi.x + x, roi.y + y, rgb);
                packed[static_cast<size_t>(y) * stride + x] =
                    static_cast<uint8_t>((static_cast<int>(rgb[0]) * 38 +
                                          static_cast<int>(rgb[1]) * 75 +
                                          static_cast<int>(rgb[2]) * 15) >> 7);
            }
        }
        gray = packed;
    }
    /* ZXing owns its C++ scratch/caches; those allocations are not silently
     * presented as bounded component-owned workspace. */
    evl_context_accounting_incomplete(context);
    ZXing::ImageView view(gray, roi.width, roi.height, ZXing::ImageFormat::Lum, static_cast<int>(stride));
    ZXing::ReaderOptions options;
    options.setFormats(ZXing::BarcodeFormat::Code128 | ZXing::BarcodeFormat::EANUPC);
    options.setTextMode(ZXing::TextMode::HRI);
    options.setTryHarder(true);
    options.setTryRotate(true);
    options.setTryInvert(true);
    options.setTryDownscale(false);
    // Zero means enumerate all symbols; capacity failures never truncate.
    options.setMaxNumberOfSymbols(0);
    const auto barcodes = ZXing::ReadBarcodes(view, options);
    size_t count = 0, payload_bytes = 0;
    for (const auto &barcode : barcodes) {
        if (!barcode.isValid()) {
            continue;
        }
        const auto text = barcode.text();
        if (text.size() > SIZE_MAX - payload_bytes) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        ++count;
        payload_bytes += text.size();
    }
    out->required_count = count;
    payload->required_bytes = payload_bytes;
    if (count > config->max_results || payload_bytes > config->max_payload_bytes) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    auto *items = out->items;
    auto *data = payload->data;
    if (reservation && count) {
        if (count > SIZE_MAX / sizeof(*items)) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        const size_t item_bytes = count * sizeof(*items);
        const auto status = reservation->allocate(reservation->user, item_bytes, payload_bytes,
                                                  &reservation->items, &reservation->payload);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
        items = static_cast<esp_vision_libs_barcode_t *>(reservation->items);
        data = reservation->payload;
        if (!evl_api_array(items, count, sizeof(*items)) ||
                reinterpret_cast<uintptr_t>(items) % alignof(esp_vision_libs_barcode_t) ||
                !evl_api_array(data, payload_bytes, 1) ||
                evl_api_overlap(items, item_bytes, data, payload_bytes) ||
                evl_api_overlap(items, item_bytes, image->data, image->size_bytes) ||
                evl_api_overlap(data, payload_bytes, image->data, image->size_bytes) ||
                evl_context_overlaps(context, items, item_bytes) ||
                evl_context_overlaps(context, data, payload_bytes)) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    } else if (count > out->capacity || payload_bytes > payload->capacity_bytes) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    size_t index = 0, offset = 0;
    for (const auto &barcode : barcodes) {
        if (!barcode.isValid()) {
            continue;
        }
        esp_vision_libs_barcode_t result{};
        const auto &position = barcode.position();
        int min_x = position[0].x, min_y = position[0].y;
        int max_x = min_x, max_y = min_y;
        for (size_t i = 0; i < 4; ++i) {
            result.corners[i] = {roi.x + position[i].x, roi.y + position[i].y};
            min_x = std::min(min_x, position[i].x);
            min_y = std::min(min_y, position[i].y);
            max_x = std::max(max_x, position[i].x);
            max_y = std::max(max_y, position[i].y);
        }
        result.box = {roi.x + min_x, roi.y + min_y, max_x - min_x + 1, max_y - min_y + 1};
        result.type = barcode_type(barcode.format());
        int degrees = barcode.orientation() % 360;
        if (degrees < 0) {
            degrees += 360;
        }
        result.rotation_radians = degrees * 0.017453292519943295f;
        result.quality = barcode.lineCount();
        const auto text = barcode.text();
        result.payload = {offset, text.size()};
        if (!text.empty()) {
            std::memcpy(data + offset, text.data(), text.size());
        }
        items[index++] = result;
        offset += text.size();
    }
    out->count = count;
    payload->size_bytes = payload_bytes;
    return ESP_VISION_LIBS_OK;
}
}

esp_vision_libs_status_t evl_zxing_read_barcodes(
    esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *image,
    esp_vision_libs_rect_t roi, const esp_vision_libs_codes_config_t *config,
    esp_vision_libs_barcode_buffer_t *out, esp_vision_libs_bytes_buffer_t *payload,
    evl_feature_reservation_t *reservation)
{
    if (barcode_busy.test_and_set(std::memory_order_acquire)) {
        return ESP_VISION_LIBS_BUSY;
    }
#ifdef EVL_BARCODE_TEST_HOOKS
    evl_barcode_test_locked();
#endif
    out->count = out->required_count = 0;
    payload->size_bytes = payload->required_bytes = 0;
    esp_vision_libs_status_t status;
    try {
        status = read_barcodes(context, image, roi, config, out, payload, reservation);
    } catch (const std::bad_alloc &) {
        status = ESP_VISION_LIBS_NO_MEMORY;
    } catch (...) {
        status = ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (status != ESP_VISION_LIBS_OK) {
        out->count = 0;
        payload->size_bytes = 0;
    }
    barcode_busy.clear(std::memory_order_release);
    return status;
}
