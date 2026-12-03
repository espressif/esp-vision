/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "tensorflow/lite/schema/schema_generated.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <climits>

// Some legacy TFLite exports preserve the filter's axis 3 on a rank-one
// convolution bias. TFLM derives channel multipliers from the filter and never
// indexes the bias by this axis. Admit only that constant, internal bias role;
// do not rewrite borrowed bytes or relax public tensor metadata.
inline bool evl_tflite_legacy_bias(const tflite::Model *model, const tflite::SubGraph *graph, size_t index)
{
    const auto *tensor = graph->tensors()->Get(index);
    const auto *q = tensor->quantization();
    if (tensor->type() != tflite::TensorType_INT32 || tensor->is_variable() ||
            !tensor->shape() || tensor->shape()->size() != 1 || tensor->shape()->Get(0) <= 0 ||
            !q || q->quantized_dimension() != 3 || !q->scale() || !q->zero_point() ||
            q->scale()->size() != size_t(tensor->shape()->Get(0)) || q->zero_point()->size() != q->scale()->size() ||
            !model->buffers() || tensor->buffer() >= model->buffers()->size()) {
        return false;
    }
    const auto *buffer = model->buffers()->Get(tensor->buffer());
    if (!buffer || buffer->offset() || buffer->size() || !buffer->data() ||
            buffer->data()->size() / sizeof(int32_t) < q->scale()->size()) {
        return false;
    }
    for (int64_t zero : *q->zero_point()) {
        if (zero != 0) {
            return false;
        }
    }
    if (!graph->inputs() || !graph->outputs() || !graph->operators() || !model->operator_codes()) {
        return false;
    }
    for (int port : *graph->inputs()) {
        if (port >= 0 && size_t(port) == index) {
            return false;
        }
    }
    for (int port : *graph->outputs()) {
        if (port >= 0 && size_t(port) == index) {
            return false;
        }
    }
    bool consumed = false;
    for (const auto *op : *graph->operators()) {
        if (!op || !op->inputs() || !op->outputs() || op->opcode_index() >= model->operator_codes()->size()) {
            return false;
        }
        for (int output : *op->outputs()) {
            if (output >= 0 && size_t(output) == index) {
                return false;
            }
        }
        for (size_t slot = 0; slot < op->inputs()->size(); ++slot) {
            const int input = op->inputs()->Get(slot);
            if (input < 0 || size_t(input) != index) {
                continue;
            }
            const auto *code = model->operator_codes()->Get(op->opcode_index());
            const int builtin = std::max(int(code->builtin_code()), int(code->deprecated_builtin_code()));
            if (slot != 2 || (builtin != tflite::BuiltinOperator_CONV_2D && builtin != tflite::BuiltinOperator_DEPTHWISE_CONV_2D)) {
                return false;
            }
            consumed = true;
        }
    }
    return consumed;
}

inline bool evl_tflite_tensor_quantization(const tflite::Model *model, const tflite::SubGraph *graph, size_t index)
{
    const auto *tensor = graph->tensors()->Get(index);
    const auto *q = tensor->quantization();
    if (!q || !q->scale() || !q->scale()->size()) {
        return true;
    }
    if (!q->zero_point() || q->zero_point()->size() != q->scale()->size()) {
        return false;
    }
    for (float scale : *q->scale()) {
        if (!std::isfinite(scale) || scale <= 0) {
            return false;
        }
    }
    /* FlatBuffer zero points are int64; TFLM stores them as int32. Check
     * before the parser narrows, then enforce each integer tensor's domain. */
    int64_t lower = INT32_MIN, upper = INT32_MAX;
    switch (tensor->type()) {
    case tflite::TensorType_INT4:
        lower = -8;
        upper = 7;
        break;
    case tflite::TensorType_INT8:
        lower = INT8_MIN;
        upper = INT8_MAX;
        break;
    case tflite::TensorType_UINT8:
        lower = 0;
        upper = UINT8_MAX;
        break;
    case tflite::TensorType_INT16:
        lower = INT16_MIN;
        upper = INT16_MAX;
        break;
    case tflite::TensorType_UINT16:
        lower = 0;
        upper = UINT16_MAX;
        break;
    case tflite::TensorType_UINT32:
    case tflite::TensorType_UINT64:
        lower = 0;
        break;
    default:
        break;
    }
    for (int64_t zero : *q->zero_point()) {
        if (zero < lower || zero > upper) {
            return false;
        }
    }
    if (q->scale()->size() > 1 && (q->quantized_dimension() < 0 || size_t(q->quantized_dimension()) >= tensor->shape()->size() ||
                                   tensor->shape()->Get(q->quantized_dimension()) != int(q->scale()->size()))) {
        return evl_tflite_legacy_bias(model, graph, index);
    }
    return true;
}
