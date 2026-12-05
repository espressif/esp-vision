/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "model_internal.hpp"
#include "image_metadata.hpp"
#include "sdkconfig.h"
#include "evl_utf8.h"
#include <cstdio>
#include <cstring>
#include <new>
#include <cmath>
#include <algorithm>

esp_vision_libs_status_t evl_model_alloc(esp_vision_libs_model_t m, size_t bytes, size_t alignment, void **out, bool persistent)
{
    const auto status = evl_alloc(m->context, EVL_POOL_PSRAM, bytes, alignment, persistent, out);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    size_t charged = 0;
    evl_pool_t pool;
    const auto found = evl_allocation_info(m->context, *out, &charged, &pool);
    if (found != ESP_VISION_LIBS_OK) {
        evl_free(m->context, *out);
        *out = nullptr;
        return found;
    }
    if (pool == EVL_POOL_INTERNAL) {
        m->info.owned_internal_bytes += charged;
    } else {
        m->info.owned_psram_bytes += charged;
    }
    return ESP_VISION_LIBS_OK;
}

esp_vision_libs_status_t evl_asset_load(esp_vision_libs_model_t m, const esp_vision_libs_asset_source_t &s, evl_asset &out, bool persistent)
{
    if (s.kind == ESP_VISION_LIBS_MEMORY_BORROW) {
        out.data = static_cast<const uint8_t *>(s.data);
        out.bytes = s.size_bytes;
        return ESP_VISION_LIBS_OK;
    }
    FILE *file = nullptr;
    size_t bytes = s.size_bytes;
    if (s.kind == ESP_VISION_LIBS_FILE) {
        file = std::fopen(s.path, "rb");
        if (!file) {
            return ESP_VISION_LIBS_IO_ERROR;
        }
        long length = 0;
        if (std::fseek(file, 0, SEEK_END) || (length = std::ftell(file)) <= 0 || std::fseek(file, 0, SEEK_SET)) {
            std::fclose(file);
            return ESP_VISION_LIBS_IO_ERROR;
        }
        bytes = static_cast<size_t>(length);
    }
    auto status = evl_model_alloc(m, bytes, 16, &out.owned, persistent);
    if (status == ESP_VISION_LIBS_OK) {
        if (file) {
            if (std::fread(out.owned, 1, bytes, file) != bytes) {
                status = ESP_VISION_LIBS_IO_ERROR;
            }
        } else {
            std::memcpy(out.owned, s.data, bytes);
        }
    }
    if (file && std::fclose(file)) {
        status = ESP_VISION_LIBS_IO_ERROR;
    }
    if (status == ESP_VISION_LIBS_OK) {
        out.data = static_cast<const uint8_t *>(out.owned);
        out.bytes = bytes;
    }
    return status;
}

esp_vision_libs_status_t evl_model_ports(esp_vision_libs_model_t m, size_t inputs, size_t outputs)
{
    if (!inputs || !outputs || inputs > SIZE_MAX / sizeof(evl_tensor) || outputs > SIZE_MAX / sizeof(evl_tensor)) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    void *a = nullptr, *b = nullptr;
    auto status = evl_model_alloc(m, inputs * sizeof(evl_tensor), alignof(evl_tensor), &a);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    m->inputs = static_cast<evl_tensor *>(a);
    m->info.input_count = inputs;
    for (size_t i = 0; i < inputs; ++i) {
        new (&m->inputs[i]) evl_tensor;
    }
    status = evl_model_alloc(m, outputs * sizeof(evl_tensor), alignof(evl_tensor), &b);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    m->outputs = static_cast<evl_tensor *>(b);
    m->info.output_count = outputs;
    for (size_t i = 0; i < outputs; ++i) {
        new (&m->outputs[i]) evl_tensor;
    }
    return ESP_VISION_LIBS_OK;
}

static void release_model(esp_vision_libs_model_t m)
{
    const auto context = m->context;
    if (m->backend) {
        m->backend->~evl_model_backend();
    }
    void *blocks[] = {m->backend_storage, m->arena, m->inputs, m->outputs, m->labels_storage, m->labels,
                      m->assets[0].owned, m->assets[1].owned
                     };
    for (void *p : blocks) {
        if (p) {
            evl_free(context, p);
        }
    }
    if (m->accounting) {
        evl_context_model_bytes_remove(context, m->info.arena_bytes, m->borrowed);
    }
    if (m->child) {
        evl_context_remove_child(context);
    }
    m->~esp_vision_libs_model();
    evl_free(context, m);
}

static esp_vision_libs_status_t prepare_labels(esp_vision_libs_model_t m)
{
    const auto &source = m->assets[EVL_ASSET_LABELS];
    if (!source.bytes) {
        return ESP_VISION_LIBS_OK;
    }
    if (std::memchr(source.data, 0, source.bytes) || source.bytes == SIZE_MAX || !evl_utf8_valid(source.data, source.bytes)) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    size_t count = source.data[source.bytes - 1] == '\n' ? 0 : 1;
    for (size_t i = 0; i < source.bytes; ++i) {
        count += source.data[i] == '\n';
    }
    if (!count || count > SIZE_MAX / sizeof(char *)) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    auto status = evl_model_alloc(m, source.bytes + 1, 1, reinterpret_cast<void **>(&m->labels_storage));
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    status = evl_model_alloc(m, count * sizeof(char *), alignof(char *), reinterpret_cast<void **>(&m->labels));
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    std::memcpy(m->labels_storage, source.data, source.bytes);
    m->labels_storage[source.bytes] = 0;
    size_t start = 0, index = 0;
    for (size_t i = 0; i <= source.bytes && index < count; ++i) {
        if (i == source.bytes || m->labels_storage[i] == '\n') {
            m->labels_storage[i] = 0;
            if (i > start && m->labels_storage[i - 1] == '\r') {
                m->labels_storage[i - 1] = 0;
            }
            m->labels[index++] = m->labels_storage + start;
            start = i + 1;
        }
    }
    m->info.labels = m->labels;
    m->info.label_count = count;
    return ESP_VISION_LIBS_OK;
}

static bool model_static_alias(esp_vision_libs_model_t m, const void *p, size_t bytes)
{
    if (evl_api_overlap(p, bytes, m, sizeof(*m)) ||
            evl_api_overlap(p, bytes, m->inputs, m->info.input_count * sizeof(evl_tensor)) ||
            evl_api_overlap(p, bytes, m->outputs, m->info.output_count * sizeof(evl_tensor)) ||
            evl_api_overlap(p, bytes, m->arena, m->arena ? m->info.arena_bytes : 0) ||
            evl_api_overlap(p, bytes, m->info.labels, m->info.label_count * sizeof(char *)) ||
            evl_api_overlap(p, bytes, m->static_labels_start, m->static_labels_bytes) ||
            evl_api_overlap(p, bytes, m->labels_storage, m->labels_storage ? m->assets[EVL_ASSET_LABELS].bytes + 1 : 0)) {
        return true;
    }
    for (auto &asset : m->assets) {
        if (evl_api_overlap(p, bytes, asset.data, asset.bytes)) {
            return true;
        }
    }
    for (size_t i = 0; i < m->info.input_count; ++i) {
        if (evl_api_overlap(p, bytes, m->inputs[i].info.dimensions, m->inputs[i].info.rank * sizeof(int32_t))) {
            return true;
        }
    }
    for (size_t i = 0; i < m->info.output_count; ++i) {
        if (evl_api_overlap(p, bytes, m->outputs[i].info.dimensions, m->outputs[i].info.rank * sizeof(int32_t))) {
            return true;
        }
    }
    return false;
}

bool evl_model_alias(esp_vision_libs_model_t m, const void *p, size_t bytes)
{
    if (model_static_alias(m, p, bytes)) {
        return true;
    }
    for (size_t i = 0; i < m->info.input_count; ++i) {
        if (evl_api_overlap(p, bytes, m->inputs[i].data, m->inputs[i].info.size_bytes)) {
            return true;
        }
    }
    for (size_t i = 0; i < m->info.output_count; ++i) {
        if (evl_api_overlap(p, bytes, m->outputs[i].data, m->outputs[i].info.size_bytes)) {
            return true;
        }
    }
    return m->backend && m->backend->aliases(p, bytes);
}

extern "C" esp_vision_libs_status_t esp_vision_libs_model_load(esp_vision_libs_context_t context,
                                                               const esp_vision_libs_model_config_t *config, esp_vision_libs_model_t *out)
{
    if (!evl_api_array(out, 1, sizeof(*out)) || (config && evl_api_overlap(out, sizeof(*out), config, sizeof(*config)))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!context || !evl_api_model_config(config) || *out ||
            evl_api_handle_asset_alias(out, sizeof(*out), &config->weights) ||
            (config->labels && evl_api_handle_asset_alias(out, sizeof(*out), config->labels))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (config->backend == ESP_VISION_LIBS_TFLITE) {
#if !ESP_VISION_LIBS_HAS_TFLITE
        return ESP_VISION_LIBS_UNSUPPORTED;
#endif
    } else {
#if !ESP_VISION_LIBS_HAS_ESPDL
        return ESP_VISION_LIBS_UNSUPPORTED;
#endif
    }
    if (config->weights.kind == ESP_VISION_LIBS_MEMORY_BORROW &&
            reinterpret_cast<uintptr_t>(config->weights.data) % 16) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    auto status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_context_overlaps(context, out, sizeof(*out))) {
        evl_context_leave(context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    void *memory = nullptr;
    status = evl_alloc(context, EVL_POOL_INTERNAL, sizeof(esp_vision_libs_model), alignof(esp_vision_libs_model), true, &memory);
    if (status != ESP_VISION_LIBS_OK) {
        evl_context_leave(context);
        return status;
    }
    auto *m = new (memory) esp_vision_libs_model;
    m->context = context;
    m->config.arena_limit_bytes = config->arena_limit_bytes;
    m->preprocess.std[0] = m->preprocess.std[1] = m->preprocess.std[2] = 1;
    m->preprocess.interpolation = ESP_VISION_LIBS_NEAREST;
    m->info.backend = config->backend;
    evl_pool_t pool;
    evl_allocation_info(context, m, &m->info.owned_internal_bytes, &pool);
    const esp_vision_libs_asset_source_t *sources[] = {&config->weights, config->labels};
    const evl_asset_role_t roles[] = {EVL_ASSET_WEIGHTS, EVL_ASSET_LABELS};
    for (size_t i = 0; status == ESP_VISION_LIBS_OK && i < 2; ++i) {
        if (!sources[i]) {
            continue;
        }
        const auto &source = *sources[i];
        status = evl_asset_load(m, source, m->assets[roles[i]]);
        if (status == ESP_VISION_LIBS_OK && source.kind == ESP_VISION_LIBS_MEMORY_BORROW) {
            if (source.size_bytes > SIZE_MAX - m->borrowed) {
                status = ESP_VISION_LIBS_INVALID_ARGUMENT;
            } else {
                m->borrowed += source.size_bytes;
            }
        }
    }
    m->info.weights_size_bytes = m->assets[EVL_ASSET_WEIGHTS].bytes;
    if (status == ESP_VISION_LIBS_OK) {
        status = prepare_labels(m);
    }
    if (status == ESP_VISION_LIBS_OK) {
        if (config->backend == ESP_VISION_LIBS_TFLITE) {
#if ESP_VISION_LIBS_HAS_TFLITE
            status = evl_tflite_create(m);
#endif
        } else {
#if ESP_VISION_LIBS_HAS_ESPDL
            status = evl_espdl_create(m);
#endif
        }
    }
    if (status == ESP_VISION_LIBS_OK) {
        try {
            status = m->backend->initialize(m);
        } catch (const std::bad_alloc &) {
            status = ESP_VISION_LIBS_NO_MEMORY;
        } catch (...) {
            status = ESP_VISION_LIBS_MODEL_ERROR;
        }
    }
    if (status == ESP_VISION_LIBS_OK) {
        if (!m->info.input_count || !m->inputs || !m->info.output_count || !m->outputs) {
            status = ESP_VISION_LIBS_MODEL_ERROR;
        }
    }
    if (status == ESP_VISION_LIBS_OK) {
        m->info.can_run_image = m->info.input_count == 1 && m->inputs &&
                                evl_image_metadata_supported(config->backend, &m->inputs[0].info);
        status = evl_context_add_child(context);
        m->child = status == ESP_VISION_LIBS_OK;
    }
    if (status == ESP_VISION_LIBS_OK) {
        status = evl_context_model_bytes_add(context, m->info.arena_bytes, m->borrowed);
        m->accounting = status == ESP_VISION_LIBS_OK;
    }
    if (status == ESP_VISION_LIBS_OK) {
        *out = m;
    } else {
        release_model(m);
    }
    evl_context_leave(context);
    return status;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_model_get_info(esp_vision_libs_model_t m, esp_vision_libs_model_info_t *out)
{
    if (!m || !evl_api_array(out, 1, sizeof(*out)) || model_static_alias(m, out, sizeof(*out))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = m->info;
    return ESP_VISION_LIBS_OK;
}
extern "C" esp_vision_libs_status_t esp_vision_libs_model_set_execution_mode(
    esp_vision_libs_model_t m, esp_vision_libs_execution_mode_t mode)
{
    if (!m || !evl_api_enum(mode, ESP_VISION_LIBS_EXECUTION_AUTO)) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!esp_vision_libs_model_supports_execution_mode(m->info.backend, mode)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const auto status = evl_context_enter(m->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (!m->failed) {
        m->execution_mode = mode;
    }
    const auto result = m->failed ? ESP_VISION_LIBS_MODEL_ERROR : ESP_VISION_LIBS_OK;
    evl_context_leave(m->context);
    return result;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_model_get_execution_mode(
    esp_vision_libs_model_t m, esp_vision_libs_execution_mode_t *out)
{
    if (!m || !evl_api_array(out, 1, sizeof(*out)) || evl_api_overlap(m, sizeof(*m), out, sizeof(*out))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const auto status = evl_context_enter(m->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_model_alias(m, out, sizeof(*out)) || evl_context_overlaps(m->context, out, sizeof(*out))) {
        evl_context_leave(m->context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = m->execution_mode;
    evl_context_leave(m->context);
    return ESP_VISION_LIBS_OK;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_model_get_tensor_info(esp_vision_libs_model_t m,
                                                                          esp_vision_libs_tensor_direction_t direction, size_t index, esp_vision_libs_tensor_info_t *out)
{
    if (!m || !evl_api_array(out, 1, sizeof(*out)) || !evl_api_enum(direction, ESP_VISION_LIBS_OUTPUT) ||
            model_static_alias(m, out, sizeof(*out))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const size_t count = direction == ESP_VISION_LIBS_INPUT ? m->info.input_count : m->info.output_count;
    if (index >= count) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    *out = (direction == ESP_VISION_LIBS_INPUT ? m->inputs : m->outputs)[index].info;
    return ESP_VISION_LIBS_OK;
}
extern "C" esp_vision_libs_status_t esp_vision_libs_model_unload(esp_vision_libs_model_t *handle)
{
    if (!handle || !*handle) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const auto m = *handle;
    if (evl_api_overlap(handle, sizeof(*handle), m, sizeof(*m))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const auto context = m->context;
    const auto status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_context_overlaps(context, handle, sizeof(*handle)) || evl_model_alias(m, handle, sizeof(*handle))) {
        evl_context_leave(context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    release_model(m);
    *handle = nullptr;
    evl_context_leave(context);
    return ESP_VISION_LIBS_OK;
}
#if ESP_VISION_LIBS_HAS_ESPDL
extern "C" esp_vision_libs_status_t esp_vision_libs_model_get_profile(esp_vision_libs_model_t m,
                                                                      esp_vision_libs_model_profile_t *out, esp_vision_libs_module_profile_buffer_t *modules)
{
    if (!m || !evl_api_array(out, 1, sizeof(*out)) || !modules ||
            !evl_api_output(modules, sizeof(*modules), modules->items, modules->capacity, sizeof(*modules->items)) ||
            evl_api_overlap(out, sizeof(*out), modules, sizeof(*modules)) ||
            evl_api_overlap(out, sizeof(*out), modules->items, modules->capacity * sizeof(*modules->items))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (m->info.backend == ESP_VISION_LIBS_TFLITE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const auto status = evl_context_enter(m->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_model_alias(m, out, sizeof(*out)) || evl_model_alias(m, modules, sizeof(*modules)) ||
            evl_model_alias(m, modules->items, modules->capacity * sizeof(*modules->items)) ||
            evl_context_overlaps(m->context, out, sizeof(*out)) ||
            evl_context_overlaps(m->context, modules, sizeof(*modules)) ||
            evl_context_overlaps(m->context, modules->items, modules->capacity * sizeof(*modules->items))) {
        evl_context_leave(m->context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_model_profile_t staged{};
    auto staged_modules = *modules;
    staged_modules.count = staged_modules.required_count = 0;
    modules->count = modules->required_count = 0;
    esp_vision_libs_status_t result;
    try {
        result = m->backend->profile(&staged, &staged_modules);
    } catch (const std::bad_alloc &) {
        result = ESP_VISION_LIBS_NO_MEMORY;
    } catch (...) {
        result = ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (result == ESP_VISION_LIBS_BACKEND_ERROR) {
        m->failed = true;
    }
    if (result == ESP_VISION_LIBS_OK) {
        *out = staged;
        *modules = staged_modules;
    } else if (result == ESP_VISION_LIBS_BUFFER_TOO_SMALL) {
        modules->required_count = staged_modules.required_count;
    }
    evl_context_leave(m->context);
    return result;
}
#endif

static bool tensor_outputs(esp_vision_libs_tensor_buffer_t *outputs, size_t count)
{
    if (!evl_api_array(outputs, count, sizeof(*outputs))) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!evl_api_output(outputs, count * sizeof(*outputs), outputs[i].data, outputs[i].capacity_bytes, 1)) {
            return false;
        }
        for (size_t j = 0; j < i; ++j) {
            if (evl_api_overlap(outputs[i].data, outputs[i].capacity_bytes, outputs[j].data, outputs[j].capacity_bytes)) {
                return false;
            }
        }
    }
    return true;
}
/* Model and context storage can change while another operation runs. Inspect
 * these ranges only after taking the context guard. */
static bool tensor_outputs_internal_alias(esp_vision_libs_model_t m, const esp_vision_libs_tensor_buffer_t *outputs, size_t count)
{
    if (evl_model_alias(m, outputs, count * sizeof(*outputs)) ||
            evl_context_overlaps(m->context, outputs, count * sizeof(*outputs))) {
        return true;
    }
    for (size_t i = 0; i < count; ++i) {
        if (evl_model_alias(m, outputs[i].data, outputs[i].capacity_bytes) ||
                evl_context_overlaps(m->context, outputs[i].data, outputs[i].capacity_bytes)) {
            return true;
        }
    }
    return false;
}
static esp_vision_libs_status_t output_capacity(esp_vision_libs_model_t m, esp_vision_libs_tensor_buffer_t *outputs, size_t count)
{
    if (count != m->info.output_count) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    bool small = false;
    for (size_t i = 0; i < count; ++i) {
        outputs[i].required_bytes = m->outputs[i].info.size_bytes;
        small |= outputs[i].capacity_bytes < outputs[i].required_bytes;
    }
    return small ? ESP_VISION_LIBS_BUFFER_TOO_SMALL : ESP_VISION_LIBS_OK;
}
static esp_vision_libs_status_t execute(esp_vision_libs_model_t m)
{
    if (m->failed) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    esp_vision_libs_status_t status;
    try {
        status = m->backend->run(m->execution_mode);
    } catch (...) {
        status = ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (status == ESP_VISION_LIBS_BACKEND_ERROR) {
        m->failed = true;
    }
    return status;
}
static void copy_outputs(esp_vision_libs_model_t m, esp_vision_libs_tensor_buffer_t *outputs)
{
    for (size_t i = 0; i < m->info.output_count; ++i) {
        std::memcpy(outputs[i].data, m->outputs[i].data, m->outputs[i].info.size_bytes);
        outputs[i].size_bytes = m->outputs[i].info.size_bytes;
    }
}
extern "C" esp_vision_libs_status_t esp_vision_libs_model_run(esp_vision_libs_model_t m,
                                                              const esp_vision_libs_tensor_view_t *inputs, size_t input_count,
                                                              esp_vision_libs_tensor_buffer_t *outputs, size_t output_count)
{
    if (!m || !evl_api_array(inputs, input_count, sizeof(*inputs)) || !tensor_outputs(outputs, output_count) ||
            evl_api_overlap(outputs, output_count * sizeof(*outputs), inputs, input_count * sizeof(*inputs))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < input_count; ++i) {
        if (!evl_api_array(inputs[i].data, inputs[i].size_bytes, 1) ||
                evl_api_overlap(outputs, output_count * sizeof(*outputs), inputs[i].data, inputs[i].size_bytes)) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        for (size_t j = 0; j < output_count; ++j) {
            if (evl_api_overlap(outputs[j].data, outputs[j].capacity_bytes, inputs[i].data, inputs[i].size_bytes) ||
                    evl_api_overlap(outputs[j].data, outputs[j].capacity_bytes, inputs, input_count * sizeof(*inputs))) {
                return ESP_VISION_LIBS_INVALID_ARGUMENT;
            }
        }
    }
    if (input_count != m->info.input_count || output_count != m->info.output_count) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < input_count; ++i) {
        if (inputs[i].size_bytes != m->inputs[i].info.size_bytes) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    auto status = evl_context_enter(m->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (tensor_outputs_internal_alias(m, outputs, output_count)) {
        evl_context_leave(m->context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < output_count; ++i) {
        outputs[i].size_bytes = outputs[i].required_bytes = 0;
    }
    status = output_capacity(m, outputs, output_count);
    if (status == ESP_VISION_LIBS_OK && m->failed) {
        status = ESP_VISION_LIBS_MODEL_ERROR;
    }
    if (status == ESP_VISION_LIBS_OK) {
        for (size_t i = 0; i < input_count; ++i) {
            std::memcpy(m->inputs[i].data, inputs[i].data, inputs[i].size_bytes);
        }
        status = execute(m);
        if (status == ESP_VISION_LIBS_OK) {
            copy_outputs(m, outputs);
        }
    }
    if (status != ESP_VISION_LIBS_OK && status != ESP_VISION_LIBS_BUFFER_TOO_SMALL) {
        for (size_t i = 0; i < output_count; ++i) {
            outputs[i].required_bytes = 0;
        }
    }
    evl_context_leave(m->context);
    return status;
}
extern "C" esp_vision_libs_status_t esp_vision_libs_model_run_image(esp_vision_libs_model_t m,
                                                                    const esp_vision_libs_image_view_t *image,
                                                                    const esp_vision_libs_preprocess_config_t *preprocess,
                                                                    esp_vision_libs_tensor_buffer_t *outputs, size_t output_count,
                                                                    esp_vision_libs_preprocess_transform_t *transform)
{
    if (!m || !evl_api_image(image) || !evl_api_array(preprocess, 1, sizeof(*preprocess)) ||
            !evl_api_enum(preprocess->interpolation, ESP_VISION_LIBS_BICUBIC) ||
            !tensor_outputs(outputs, output_count) || (transform && !evl_api_array(transform, 1, sizeof(*transform))) ||
            evl_api_overlap(outputs, output_count * sizeof(*outputs), image, sizeof(*image)) ||
            evl_api_overlap(outputs, output_count * sizeof(*outputs), image->data, image->size_bytes) ||
            evl_api_overlap(outputs, output_count * sizeof(*outputs), preprocess, sizeof(*preprocess)) ||
            (transform && (evl_api_overlap(transform, sizeof(*transform), image, sizeof(*image)) ||
                           evl_api_overlap(transform, sizeof(*transform), image->data, image->size_bytes) ||
                           evl_api_overlap(transform, sizeof(*transform), preprocess, sizeof(*preprocess)) ||
                           evl_api_overlap(transform, sizeof(*transform), outputs, output_count * sizeof(*outputs))))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    for (unsigned i = 0; i < 3; ++i) {
        if (!std::isfinite(preprocess->mean[i]) || !std::isfinite(preprocess->std[i]) || preprocess->std[i] == 0) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    for (size_t i = 0; i < output_count; ++i) {
        if (evl_api_overlap(outputs[i].data, outputs[i].capacity_bytes, image, sizeof(*image)) ||
                evl_api_overlap(outputs[i].data, outputs[i].capacity_bytes, image->data, image->size_bytes) ||
                evl_api_overlap(outputs[i].data, outputs[i].capacity_bytes, preprocess, sizeof(*preprocess)) ||
                (transform && evl_api_overlap(outputs[i].data, outputs[i].capacity_bytes, transform, sizeof(*transform)))) {
            return ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
    }
    if (output_count != m->info.output_count) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    if (!m->info.can_run_image || (image->format != ESP_VISION_LIBS_GRAY8 && image->format != ESP_VISION_LIBS_RGB565_LE) ||
            (preprocess->interpolation != ESP_VISION_LIBS_NEAREST && preprocess->interpolation != ESP_VISION_LIBS_BILINEAR)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    auto status = evl_context_enter(m->context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (tensor_outputs_internal_alias(m, outputs, output_count) ||
            (transform && (evl_model_alias(m, transform, sizeof(*transform)) || evl_context_overlaps(m->context, transform, sizeof(*transform))))) {
        evl_context_leave(m->context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < output_count; ++i) {
        outputs[i].size_bytes = outputs[i].required_bytes = 0;
    }
    status = output_capacity(m, outputs, output_count);
    if (status == ESP_VISION_LIBS_OK && m->failed) {
        status = ESP_VISION_LIBS_MODEL_ERROR;
    }
    if (status == ESP_VISION_LIBS_OK) {
        const auto saved = m->preprocess;
        m->preprocess = *preprocess;
        try {
            status = m->backend->evl_model_backend::image(m, image);
            if (status == ESP_VISION_LIBS_OK) {
                status = execute(m);
            }
        } catch (const std::bad_alloc &) {
            status = ESP_VISION_LIBS_NO_MEMORY;
        } catch (...) {
            m->failed = true;
            status = ESP_VISION_LIBS_BACKEND_ERROR;
        }
        if (status == ESP_VISION_LIBS_BACKEND_ERROR) {
            m->failed = true;
        }
        m->preprocess = saved;
    }
    if (status == ESP_VISION_LIBS_OK) {
        copy_outputs(m, outputs);
        if (transform) {
            *transform = {image->width, image->height,
                          static_cast<uint32_t>(m->inputs[0].info.dimensions[2]),
                          static_cast<uint32_t>(m->inputs[0].info.dimensions[1]),
                          m->resized_width, m->resized_height, m->border_left, m->border_top,
                          m->inverse_x, m->inverse_y
                         };
        }
    }
    if (status != ESP_VISION_LIBS_OK && status != ESP_VISION_LIBS_BUFFER_TOO_SMALL) {
        for (size_t i = 0; i < output_count; ++i) {
            outputs[i].required_bytes = 0;
        }
    }
    evl_context_leave(m->context);
    return status;
}
