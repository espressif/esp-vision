/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "model_internal.hpp"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/schema/schema_generated.h"
#include "flatbuffers/verifier.h"
#include "tensorflow/lite/micro/arena_allocator/single_arena_buffer_allocator.h"
#include "tensorflow/lite/micro/memory_planner/greedy_memory_planner.h"
#include "tflite_ops.hpp"
#include "tflite_validate.hpp"
#include <new>
#include <cmath>
#include <algorithm>
#include <climits>

namespace {
using Resolver = tflite::MicroMutableOpResolver<96>;
class Backend final : public evl_model_backend {
    Resolver resolver;
    alignas(tflite::MicroInterpreter) unsigned char interpreter_storage[sizeof(tflite::MicroInterpreter)];
    tflite::MicroInterpreter *interpreter = nullptr;
    static esp_vision_libs_status_t describe(TfLiteTensor *tensor, const char *name, evl_tensor &port)
    {
        if (!tensor || !tensor->data.raw || !tensor->dims || tensor->dims->size <= 0 || !tensor->bytes || tensor->is_variable) {
            return ESP_VISION_LIBS_UNSUPPORTED;
        }
        size_t element = 0;
        switch (tensor->type) {
        case kTfLiteFloat32:
            port.info.dtype = ESP_VISION_LIBS_F32;
            element = 4;
            break;
        case kTfLiteInt8:
            port.info.dtype = ESP_VISION_LIBS_I8;
            element = 1;
            break;
        case kTfLiteUInt8:
            port.info.dtype = ESP_VISION_LIBS_U8;
            element = 1;
            break;
        case kTfLiteInt16:
            port.info.dtype = ESP_VISION_LIBS_I16;
            element = 2;
            break;
        case kTfLiteUInt16:
            port.info.dtype = ESP_VISION_LIBS_U16;
            element = 2;
            break;
        case kTfLiteInt32:
            port.info.dtype = ESP_VISION_LIBS_I32;
            element = 4;
            break;
        default:
            return ESP_VISION_LIBS_UNSUPPORTED;
        }
        size_t bytes = element;
        for (int i = 0; i < tensor->dims->size; ++i) {
            if (tensor->dims->data[i] <= 0 || static_cast<size_t>(tensor->dims->data[i]) > SIZE_MAX / bytes) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
            bytes *= tensor->dims->data[i];
        }
        if (bytes != tensor->bytes) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
        port.data = tensor->data.raw;
        port.info.name = name ? name : "";
        port.info.dimensions = reinterpret_cast<const int32_t *>(tensor->dims->data);
        port.info.rank = tensor->dims->size;
        port.info.size_bytes = tensor->bytes;
        port.info.quantization.axis = -1;
        if (tensor->quantization.type == kTfLiteAffineQuantization) {
            auto *q = static_cast<TfLiteAffineQuantization *>(tensor->quantization.params);
            if (!q || !q->scale || !q->zero_point || q->scale->size < 1 || q->scale->size != q->zero_point->size) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
            const int n = q->scale->size;
            if (n > 1 && (q->quantized_dimension < 0 || q->quantized_dimension >= tensor->dims->size || tensor->dims->data[q->quantized_dimension] != n)) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
            for (int i = 0; i < n; ++i) {
                if (!std::isfinite(q->scale->data[i]) || q->scale->data[i] <= 0) {
                    return ESP_VISION_LIBS_MODEL_ERROR;
                }
            }
            port.info.quantization.kind = ESP_VISION_LIBS_QUANT_AFFINE;
            port.info.quantization.count = n;
            port.info.quantization.axis = n == 1 ? -1 : q->quantized_dimension;
            port.info.quantization.scales = q->scale->data;
            port.info.quantization.zero_points = reinterpret_cast<const int32_t *>(q->zero_point->data);
        } else if (tensor->quantization.type != kTfLiteNoQuantization) {
            return ESP_VISION_LIBS_UNSUPPORTED;
        }
        return ESP_VISION_LIBS_OK;
    }
public:
    ~Backend() override
    {
        if (interpreter) {
            interpreter->~MicroInterpreter();
        }
    }
    esp_vision_libs_status_t initialize(esp_vision_libs_model_t m) override
    {
        const auto &weights = m->assets[EVL_ASSET_WEIGHTS];
        flatbuffers::Verifier verifier(weights.data, weights.bytes);
        if (!tflite::VerifyModelBuffer(verifier)) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
        const auto *model = tflite::GetModel(weights.data);
        if (model->version() != TFLITE_SCHEMA_VERSION || !model->subgraphs() || model->subgraphs()->size() != 1) {
            return ESP_VISION_LIBS_UNSUPPORTED;
        }
        if (!model->buffers()) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
        const auto *graph = model->subgraphs()->Get(0);
        if (!graph || !graph->tensors() || !graph->inputs() || !graph->outputs()) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
        for (size_t tensor_index = 0; tensor_index < graph->tensors()->size(); ++tensor_index) {
            const auto *tensor = graph->tensors()->Get(tensor_index);
            if (!tensor || tensor->is_variable() || !tensor->shape()) {
                return ESP_VISION_LIBS_UNSUPPORTED;
            }
            if (tensor->buffer() >= model->buffers()->size()) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
            size_t elements = 1;
            for (int d : *tensor->shape()) {
                if (d <= 0) {
                    return ESP_VISION_LIBS_UNSUPPORTED;
                }
                if (size_t(d) > size_t(INT_MAX) / elements) {
                    return ESP_VISION_LIBS_MODEL_ERROR;
                }
                elements *= d;
            }
            size_t bits = 0;
            switch (tensor->type()) {
            case tflite::TensorType_FLOAT32:
            case tflite::TensorType_INT32:
            case tflite::TensorType_UINT32:
                bits = 32;
                break;
            case tflite::TensorType_FLOAT16:
            case tflite::TensorType_INT16:
            case tflite::TensorType_UINT16:
                bits = 16;
                break;
            case tflite::TensorType_INT8:
            case tflite::TensorType_UINT8:
            case tflite::TensorType_BOOL:
                bits = 8;
                break;
            case tflite::TensorType_INT64:
            case tflite::TensorType_UINT64:
            case tflite::TensorType_FLOAT64:
                bits = 64;
                break;
            case tflite::TensorType_INT4:
                bits = 4;
                break;
            default:
                return ESP_VISION_LIBS_UNSUPPORTED;
            }
            if (elements > (SIZE_MAX - 7) / bits) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
            const auto *buffer = model->buffers()->Get(tensor->buffer());
            if (!buffer || buffer->offset() || buffer->size()) {
                return ESP_VISION_LIBS_UNSUPPORTED;
            }
            if (buffer->data() && buffer->data()->size() && buffer->data()->size() < (elements * bits + 7) / 8) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
            if (!evl_tflite_tensor_quantization(model, graph, tensor_index)) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
            // A symbolic export signature is compatible with fixed concrete
            // dimensions. This API never resizes tensors; actual dynamic
            // allocation is rejected by AllocateTensors/metadata validation.
        }
        for (int index : *graph->inputs()) {
            if (index < 0 || size_t(index) >= graph->tensors()->size()) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
        }
        for (int index : *graph->outputs()) {
            if (index < 0 || size_t(index) >= graph->tensors()->size()) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
        }
        if (!model->operator_codes() || !graph->operators()) {
            return ESP_VISION_LIBS_MODEL_ERROR;
        }
        for (const auto *op : *graph->operators()) {
            if (!op || op->opcode_index() >= model->operator_codes()->size() || !op->inputs() || !op->outputs()) {
                return ESP_VISION_LIBS_MODEL_ERROR;
            }
            for (int index : *op->inputs()) {
                if (index < -1 || (index >= 0 && size_t(index) >= graph->tensors()->size())) {
                    return ESP_VISION_LIBS_MODEL_ERROR;
                }
            }
            for (int index : *op->outputs()) {
                if (index < 0 || size_t(index) >= graph->tensors()->size()) {
                    return ESP_VISION_LIBS_MODEL_ERROR;
                }
            }
        }
        if (evl_tflite_register_ops(&resolver) != kTfLiteOk) {
            return ESP_VISION_LIBS_BACKEND_ERROR;
        }
        for (const auto *op : *graph->operators()) {
            const auto *code = model->operator_codes()->Get(op->opcode_index());
            const auto builtin = static_cast<tflite::BuiltinOperator>(std::max(int(code->builtin_code()), int(code->deprecated_builtin_code())));
            if (builtin == tflite::BuiltinOperator_CUSTOM) {
                if (!code->custom_code() || !resolver.FindOp(code->custom_code()->c_str())) {
                    return ESP_VISION_LIBS_UNSUPPORTED;
                }
            } else if (!resolver.FindOp(builtin)) {
                return ESP_VISION_LIBS_UNSUPPORTED;
            }
        }
        // TFLM constructs three allocator objects with placement-new without
        // checking for null storage. Reject undersized arenas before entering it.
        constexpr size_t bootstrap = sizeof(tflite::SingleArenaBufferAllocator) + alignof(tflite::SingleArenaBufferAllocator) - 1 +
                                     sizeof(tflite::GreedyMemoryPlanner) + alignof(tflite::GreedyMemoryPlanner) - 1 +
                                     sizeof(tflite::MicroAllocator) + alignof(tflite::MicroAllocator) - 1 + 16;
        if (m->config.arena_limit_bytes < bootstrap) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        auto status = evl_model_alloc(m, m->config.arena_limit_bytes, 16, &m->arena);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
        interpreter = new (interpreter_storage) tflite::MicroInterpreter(model, resolver,
                                                                         static_cast<uint8_t *>(m->arena), m->config.arena_limit_bytes);
        if (interpreter->AllocateTensors() != kTfLiteOk) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        // arena_limit_bytes is a ceiling. Probe within it, then retain only
        // the model's measured requirement plus allocator headroom.
        constexpr size_t alignment = 16, headroom = 1024;
        size_t used = interpreter->arena_used_bytes();
        if (used > SIZE_MAX - headroom - alignment + 1) {
            return ESP_VISION_LIBS_NO_MEMORY;
        }
        size_t retained = std::min(m->config.arena_limit_bytes,
                                   ((used + alignment - 1) & ~(alignment - 1)) + headroom);
        if (retained < m->config.arena_limit_bytes) {
            interpreter->~MicroInterpreter();
            interpreter = nullptr;
            size_t charged = 0;
            evl_pool_t pool;
            status = evl_allocation_info(m->context, m->arena, &charged, &pool);
            if (status != ESP_VISION_LIBS_OK) {
                return status;
            }
            status = evl_free(m->context, m->arena);
            if (status != ESP_VISION_LIBS_OK) {
                return status;
            }
            m->arena = nullptr;
            if (pool == EVL_POOL_INTERNAL) {
                m->info.owned_internal_bytes -= charged;
            } else {
                m->info.owned_psram_bytes -= charged;
            }
            status = evl_model_alloc(m, retained, alignment, &m->arena);
            if (status != ESP_VISION_LIBS_OK) {
                return status;
            }
            interpreter = new (interpreter_storage) tflite::MicroInterpreter(model, resolver,
                                                                             static_cast<uint8_t *>(m->arena), retained);
            if (interpreter->AllocateTensors() != kTfLiteOk) {
                return ESP_VISION_LIBS_NO_MEMORY;
            }
        }
        m->info.arena_bytes = retained;
        status = evl_model_ports(m, interpreter->inputs_size(), interpreter->outputs_size());
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
        for (size_t i = 0; i < m->info.input_count; ++i) {
            status = describe(interpreter->input(i), graph->tensors()->Get(graph->inputs()->Get(i))->name() ? graph->tensors()->Get(graph->inputs()->Get(i))->name()->c_str() : "", m->inputs[i]);
            if (status != ESP_VISION_LIBS_OK) {
                return status;
            }
        }
        for (size_t i = 0; i < m->info.output_count; ++i) {
            status = describe(interpreter->output(i), graph->tensors()->Get(graph->outputs()->Get(i))->name() ? graph->tensors()->Get(graph->outputs()->Get(i))->name()->c_str() : "", m->outputs[i]);
            if (status != ESP_VISION_LIBS_OK) {
                return status;
            }
        }
        return ESP_VISION_LIBS_OK;
    }
    esp_vision_libs_status_t run(esp_vision_libs_execution_mode_t) override
    {
        return interpreter->Invoke() == kTfLiteOk ? ESP_VISION_LIBS_OK : ESP_VISION_LIBS_BACKEND_ERROR;
    }
};
}
esp_vision_libs_status_t evl_tflite_create(esp_vision_libs_model_t m)
{
    auto status = evl_model_alloc(m, sizeof(Backend), alignof(Backend), &m->backend_storage);
    if (status == ESP_VISION_LIBS_OK) {
        m->backend = new (m->backend_storage) Backend;
    }
    return status;
}
