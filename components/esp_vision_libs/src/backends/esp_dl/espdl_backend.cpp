/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "espdl_backend.hpp"
#include "espdl_schedule.hpp"
#include "evl_espdl_pie_guard.hpp"
#include "evl_espdl_arena.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "ocr_kernel.h"
#include "espdl_ops_validate.hpp"
#include "imagenet_category_name.hpp"
extern "C" {
#include "evl_image.h"
}
#include <new>
#include <cstring>
#include <algorithm>
#include <climits>
#include <memory>

const char *const *evl_imagenet_labels(size_t *count)
{
    *count = sizeof(imagenet_cat_names) / sizeof(imagenet_cat_names[0]);
    return imagenet_cat_names;
}

namespace {
// Bases are destroyed in reverse declaration order. The graph must release its
// modules and tensors while their FlatBuffer metadata is still alive.
class FbsOwner {
protected:
    std::unique_ptr<fbs::FbsModel> asset_model;
};
class AssetGraph final : private FbsOwner, public dl::Model {
public:
    AssetGraph() : dl::Model(static_cast<fbs::FbsModel *>(nullptr), 0, dl::MEMORY_MANAGER_GREEDY) {}

    esp_err_t load_asset(const uint8_t *data, size_t bytes, bool copy_parameters)
    {
        // FbsLoader may move FLASH_RODATA to PSRAM under CONFIG_SPIRAM_RODATA.
        // Construct an explicit non-owning view instead: the enclosing Libs
        // model owns COPY/FILE storage, and the caller owns BORROW storage.
        // SDCARD denotes a RAM-resident FlatBuffer to the pinned backend;
        // this constructor performs no file I/O. Classify the actual storage.
        const auto location = esp_ptr_external_ram(data) || esp_ptr_in_dram(data)
                              ? fbs::MODEL_LOCATION_IN_SDCARD : fbs::MODEL_LOCATION_IN_FLASH_RODATA;
        asset_model.reset(new fbs::FbsModel(data, bytes, location,
                                            false, false, false, copy_parameters));
        return dl::Model::load(asset_model.get());
    }
};
}

esp_vision_libs_status_t evl_espdl_graph(const evl_asset &weights, size_t arena_limit, dl::Model **out, size_t *internal, size_t *psram,
                                         const espdl::Model **schema)
{
    *out = nullptr;
    if (weights.bytes < 16 || (std::memcmp(weights.data, "EDL1", 4) && std::memcmp(weights.data, "EDL2", 4))) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    uint32_t mode, size;
    std::memcpy(&mode, weights.data + 4, 4);
    std::memcpy(&size, weights.data + 8, 4);
    const size_t offset = weights.data[3] == '1' ? 12 : 16;
    if (mode || !size || size > weights.bytes - offset) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    flatbuffers::Verifier verifier(weights.data + offset, size);
    if (!espdl::VerifyModelBuffer(verifier) || !evl_espdl_semantics(espdl::GetModel(weights.data + offset))) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    const auto *verified_model = espdl::GetModel(weights.data + offset);
    if (!evl_supported_operators(verified_model)) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    try {
        if (!evl_graph_operations(verified_model)) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
    } catch (const std::bad_alloc &) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    // EDL1 forces an internal parameter copy; accepting it would violate BORROW.
    if (weights.data[3] != '2' && !weights.owned) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    if (!evl_espdl_arena_begin(arena_limit)) {
        return ESP_VISION_LIBS_BUSY;
    }
    const size_t before_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL), before_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    // Parameters remain views of the supplied asset. No hidden BORROW copy.
    dl::Model *graph = nullptr;
    try {
        // Construct ownership first. Public load/build then run on a fully
        // formed object, whose destructor can release partial graph state.
        auto *asset_graph = new (std::nothrow) AssetGraph;
        graph = asset_graph;
        if (asset_graph && asset_graph->load_asset(weights.data + offset, size, offset == 12) == ESP_OK) {
            graph->build(0, dl::MEMORY_MANAGER_GREEDY, false);
        }
    } catch (const std::bad_alloc &) {
        delete graph;
        evl_espdl_arena_end();
        return ESP_VISION_LIBS_NO_MEMORY;
    } catch (...) {
        delete graph;
        evl_espdl_arena_end();
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    const bool arena_failed = evl_espdl_arena_failed();
    evl_espdl_arena_end();
    if (!graph) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    if (arena_failed) {
        delete graph;
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    bool ready = graph->get_fbs_model() && !graph->get_inputs().empty() && !graph->get_outputs().empty();
    for (const auto &entry : graph->get_inputs()) {
        ready &= entry.second && entry.second->get_bytes() > 0 && entry.second->get_element_ptr();
    }
    for (const auto &entry : graph->get_outputs()) {
        ready &= entry.second && entry.second->get_bytes() > 0 && entry.second->get_element_ptr();
    }
    if (!ready) {
        delete graph;
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    const size_t after_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL), after_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    if (internal) {
        *internal = before_internal > after_internal ? before_internal - after_internal : 0;
    }
    if (psram) {
        *psram = before_psram > after_psram ? before_psram - after_psram : 0;
    }
    *out = graph;
    if (schema) {
        *schema = verified_model;
    }
    return ESP_VISION_LIBS_OK;
}

static esp_vision_libs_status_t describe(const std::string &name, dl::TensorBase *tensor, evl_tensor &port)
{
    if (tensor->shape.empty() || tensor->exponent.is_per_channel()) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    size_t element = 0;
    switch (tensor->dtype) {
    case dl::DATA_TYPE_FLOAT:
        port.info.dtype = ESP_VISION_LIBS_F32;
        element = 4;
        break;
    case dl::DATA_TYPE_INT8:
        port.info.dtype = ESP_VISION_LIBS_I8;
        element = 1;
        break;
    case dl::DATA_TYPE_UINT8:
        port.info.dtype = ESP_VISION_LIBS_U8;
        element = 1;
        break;
    case dl::DATA_TYPE_INT16:
        port.info.dtype = ESP_VISION_LIBS_I16;
        element = 2;
        break;
    case dl::DATA_TYPE_UINT16:
        port.info.dtype = ESP_VISION_LIBS_U16;
        element = 2;
        break;
    case dl::DATA_TYPE_INT32:
        port.info.dtype = ESP_VISION_LIBS_I32;
        element = 4;
        break;
    default:
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    size_t bytes = element;
    for (int d : tensor->shape) {
        if (d <= 0 || size_t(d) > SIZE_MAX / bytes) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
        bytes *= d;
    }
    if (bytes != size_t(tensor->get_bytes())) {
        return ESP_VISION_LIBS_MODEL_ERROR;
    }
    port.info.name = name.c_str();
    port.info.rank = tensor->shape.size();
    port.info.dimensions = reinterpret_cast<const int32_t *>(tensor->shape.data());
    port.info.size_bytes = bytes;
    port.data = tensor->get_element_ptr();
    port.info.quantization.axis = -1;
    if (port.info.dtype != ESP_VISION_LIBS_F32) {
        port.exponent = tensor->get_exponent();
        if (port.exponent < -126 || port.exponent > 126) {
            return ESP_VISION_LIBS_UNSUPPORTED;
        }
        port.info.quantization.kind = ESP_VISION_LIBS_QUANT_POWER_OF_TWO;
        port.info.quantization.count = 1;
        port.info.quantization.exponents = &port.exponent;
    }
    return ESP_VISION_LIBS_OK;
}

// GEMM temporarily reshapes tensors while running. Its std::vector storage
// can move even though the final public shape is unchanged. Metadata borrowed
// from Libs must instead remain stable until the model is unloaded.
static esp_vision_libs_status_t preserve_dimensions(esp_vision_libs_model_t model, int32_t **owned)
{
    size_t count = 0;
    for (unsigned direction = 0; direction < 2; ++direction) {
        const size_t ports = direction ? model->info.output_count : model->info.input_count;
        const auto *tensors = direction ? model->outputs : model->inputs;
        for (size_t i = 0; i < ports; ++i) {
            if (tensors[i].info.rank > SIZE_MAX / sizeof(int32_t) - count) {
                return ESP_VISION_LIBS_NO_MEMORY;
            }
            count += tensors[i].info.rank;
        }
    }
    void *storage = nullptr;
    auto status = evl_model_alloc(model, count * sizeof(int32_t), alignof(int32_t), &storage);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    auto *cursor = static_cast<int32_t *>(storage);
    for (unsigned direction = 0; direction < 2; ++direction) {
        const size_t ports = direction ? model->info.output_count : model->info.input_count;
        auto *tensors = direction ? model->outputs : model->inputs;
        for (size_t i = 0; i < ports; ++i) {
            const size_t rank = tensors[i].info.rank;
            std::memcpy(cursor, tensors[i].info.dimensions, rank * sizeof(*cursor));
            tensors[i].info.dimensions = cursor;
            cursor += rank;
        }
    }
    *owned = static_cast<int32_t *>(storage);
    return ESP_VISION_LIBS_OK;
}

evl_espdl_backend::~evl_espdl_backend()
{
    delete graph;
    if (tensor_dimensions) {
        evl_free(context, tensor_dimensions);
    }
    if (module_names) {
        evl_free(context, module_names);
    }
}
bool evl_espdl_backend::aliases(const void *p, size_t bytes) const
{
    if (evl_api_overlap(p, bytes, module_names, module_count * sizeof(*module_names))) {
        return true;
    }
    if (graph) {
        for (const auto *ports : {
                    &graph->get_inputs(), &graph->get_outputs()
                }) {
            for (const auto &v : *ports) {
                if (evl_api_overlap(p, bytes, v.first.c_str(), v.first.size() + 1)) {
                    return true;
                }
            }
        }
    }
    return false;
}
esp_vision_libs_status_t evl_espdl_backend::initialize(esp_vision_libs_model_t m)
{
    context = m->context;
    evl_context_accounting_incomplete(m->context);
    const espdl::Model *schema = nullptr;
    auto status = evl_espdl_graph(m->assets[EVL_ASSET_WEIGHTS], m->config.arena_limit_bytes,
                                  &graph, &load_internal, &load_psram, &schema);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    const auto memory = graph->get_memory_info();
    const auto variable = memory.find("variable");
    if (variable != memory.end()) {
        m->info.arena_bytes = variable->second.internal + variable->second.psram;
    }
    status = evl_model_ports(m, graph->get_inputs().size(), graph->get_outputs().size());
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    size_t index = 0;
    for (const auto &entry : graph->get_inputs()) {
        status = describe(entry.first, entry.second, m->inputs[index++]);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
    }
    index = 0;
    for (const auto &entry : graph->get_outputs()) {
        status = describe(entry.first, entry.second, m->outputs[index++]);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
    }
    status = preserve_dimensions(m, &tensor_dimensions);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    /* The loader already built the execution order. Profile labels can be
       borrowed from the verified asset and retain their alphabetical order. */
    const auto &nodes = *schema->graph()->node();
    if (nodes.size() > SIZE_MAX / sizeof(module_name)) {
        return ESP_VISION_LIBS_NO_MEMORY;
    }
    module_count = nodes.size();
    status = evl_model_alloc(m, module_count * sizeof(module_name), alignof(module_name),
                             reinterpret_cast<void **>(&module_names));
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    size_t module_index = 0;
    for (const auto *node : nodes) {
        module_names[module_index++] = {node->name()->c_str(), node->op_type()->c_str()};
    }
    std::sort(module_names, module_names + module_count, [](const module_name & a, const module_name & b) {
        return std::strcmp(a.name, b.name) < 0;
    });
    return ESP_VISION_LIBS_OK;
}
esp_vision_libs_status_t evl_espdl_backend::run(esp_vision_libs_execution_mode_t mode)
{
    const auto runtime_mode = mode == ESP_VISION_LIBS_EXECUTION_AUTO ?
                              dl::RUNTIME_MODE_AUTO : dl::RUNTIME_MODE_SINGLE_CORE;
    const auto start = evl_port_now_us();
    evl_espdl_pie_guard pie_guard;
    evl_espdl_run_cooperative(graph, runtime_mode, module_count, evl_port_now_us, [&pie_guard]() {
        pie_guard.restore();
        evl_port_yield();
        pie_guard.prepare();
    });
    elapsed = evl_port_now_us() - start;
    ran = true;
    return ESP_VISION_LIBS_OK;
}
esp_vision_libs_status_t evl_espdl_backend::profile(esp_vision_libs_model_profile_t *out, esp_vision_libs_module_profile_buffer_t *modules)
{
    const auto memory = graph->get_memory_info();
    const char *names[] = {"fbs_model", "parameter", "parameter_copy", "variable", "others", "total"};
    esp_vision_libs_profile_memory_t *fields[] = {&out->fbs_model, &out->parameter, &out->parameter_copy, &out->variable, &out->others, &out->total};
    for (size_t i = 0; i < 6; ++i) {
        const auto e = memory.find(names[i]);
        if (e != memory.end()) {
            *fields[i] = {e->second.internal, e->second.psram, e->second.flash};
        }
    }
    // Public load/build follows construction so the vendor constructor-only
    // total is stale. Preserve its heap-delta definition over the complete
    // load operation; these third-party measurements are not budget accounting.
    size_t fbs_internal = 0, fbs_psram = 0, rodata_psram = 0, fbs_flash = 0;
    graph->get_fbs_model()->get_model_size(&fbs_internal, &fbs_psram, &rodata_psram, &fbs_flash);
    // The supplied FlatBuffer predates graph loading, so include its residency
    // separately from load-time heap deltas. This includes borrowed storage.
    out->total = {load_internal + fbs_internal, load_psram + fbs_psram + rodata_psram, fbs_flash};
    auto remaining = [](size_t total, size_t a, size_t b, size_t c) {
        for (size_t v : {
                    a, b, c
                }) {
            total = total > v ? total - v : 0;
        }
        return total;
    };
    out->others = {remaining(out->total.internal_bytes, out->fbs_model.internal_bytes, out->parameter_copy.internal_bytes, out->variable.internal_bytes),
                   remaining(out->total.psram_bytes, out->fbs_model.psram_bytes, out->parameter_copy.psram_bytes, out->variable.psram_bytes), 0
                  };
    out->total_latency_us = ran ? elapsed : 0;
    out->latency_valid = ran;
    modules->required_count = module_count;
    if (modules->capacity < module_count) {
        return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    }
    for (size_t i = 0; i < module_count; ++i) {
        const auto &entry = module_names[i];
        modules->items[modules->count++] = {entry.name, entry.type, 0, false};
    }
    return ESP_VISION_LIBS_OK;
}
esp_vision_libs_status_t evl_espdl_create(esp_vision_libs_model_t m)
{
    auto status = evl_model_alloc(m, sizeof(evl_espdl_backend), alignof(evl_espdl_backend), &m->backend_storage);
    if (status == ESP_VISION_LIBS_OK) {
        m->backend = new (m->backend_storage) evl_espdl_backend;
    }
    return status;
}
