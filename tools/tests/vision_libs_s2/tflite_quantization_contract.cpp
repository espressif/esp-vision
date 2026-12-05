/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "tflite_validate.hpp"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <vector>

int main(int argc, char **argv)
{
    assert(argc == 2);
    std::ifstream stream(argv[1], std::ios::binary);
    assert(stream.good());
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    assert(bytes.size() == 300568);
    uint32_t hash = 2166136261U;
    for (uint8_t byte : bytes) {
        hash = (hash ^ byte) * 16777619U;
    }
    assert(hash == 0x20a1f252U);
    flatbuffers::Verifier verifier(bytes.data(), bytes.size());
    assert(tflite::VerifyModelBuffer(verifier));
    const auto *model = tflite::GetModel(bytes.data());
    const auto *graph = model->subgraphs()->Get(0);
    size_t legacy = 0;
    for (size_t i = 0; i < graph->tensors()->size(); ++i) {
        assert(evl_tflite_tensor_quantization(model, graph, i));
        legacy += evl_tflite_legacy_bias(model, graph, i);
    }
    assert(legacy == 14);
    constexpr size_t target = 33;
    assert(evl_tflite_legacy_bias(model, graph, target));
    size_t consumer = 0;
    while (consumer < graph->operators()->size() && (graph->operators()->Get(consumer)->inputs()->size() < 3 ||
                                                     graph->operators()->Get(consumer)->inputs()->Get(2) != int(target))) {
        ++consumer;
    }
    assert(consumer < graph->operators()->size());
    size_t rejected = 0;
    const auto reject = [&](const std::function<void(tflite::ModelT &)> &mutate) {
        std::unique_ptr<tflite::ModelT> native(model->UnPack());
        mutate(*native);
        flatbuffers::DefaultAllocator allocator;
        flatbuffers::FlatBufferBuilder builder(1024, &allocator);
        tflite::FinishModelBuffer(builder, tflite::Model::Pack(builder, native.get()));
        flatbuffers::Verifier check(builder.GetBufferPointer(), builder.GetSize());
        assert(tflite::VerifyModelBuffer(check));
        const auto *changed = tflite::GetModel(builder.GetBufferPointer());
        assert(!evl_tflite_tensor_quantization(changed, changed->subgraphs()->Get(0), target));
        ++rejected;
    };
    reject([&](auto & m) {
        m.subgraphs[0]->tensors[target]->quantization->quantized_dimension = -1;
    });
    reject([&](auto & m) {
        m.subgraphs[0]->operators[consumer]->inputs[0] = target;
    });
    reject([&](auto & m) {
        m.subgraphs[0]->inputs.push_back(target);
    });
    reject([&](auto & m) {
        m.subgraphs[0]->outputs.push_back(target);
    });
    reject([&](auto & m) {
        m.subgraphs[0]->tensors[target]->buffer = 0;
    });
    reject([&](auto & m) {
        m.subgraphs[0]->tensors[target]->shape[0] += 1;
    });
    reject([&](auto & m) {
        m.subgraphs[0]->operators[consumer]->outputs.push_back(target);
    });
    reject([&](auto & m) {
        m.subgraphs[0]->tensors[target]->quantization->scale[0] = 0;
    });
    reject([&](auto & m) {
        m.subgraphs[0]->tensors[target]->quantization->scale[0] = std::numeric_limits<float>::infinity();
    });
    reject([&](auto & m) {
        m.subgraphs[0]->tensors[target]->quantization->zero_point[0] = 1;
    });
    reject([&](auto & m) {
        m.subgraphs[0]->tensors[target]->quantization->zero_point.pop_back();
    });
    reject([&](auto & m) {
        m.subgraphs[0]->tensors[target]->type = tflite::TensorType_INT8;
    });
    reject([&](auto & m) {
        m.subgraphs[0]->tensors[target]->is_variable = true;
    });
    reject([&](auto & m) {
        m.buffers[m.subgraphs[0]->tensors[target]->buffer]->data.resize(4);
    });
    reject([&](auto & m) {
        const auto code = m.subgraphs[0]->operators[consumer]->opcode_index;
        m.operator_codes[code]->builtin_code = tflite::BuiltinOperator_ADD;
        m.operator_codes[code]->deprecated_builtin_code = tflite::BuiltinOperator_ADD;
    });
    reject([&](auto & m) {
        m.subgraphs[0]->operators[consumer]->inputs[2] = -1;
    });
    const size_t input_index = size_t(graph->inputs()->Get(0));
    const auto check_zero = [&](tflite::TensorType type, int64_t zero, bool expected) {
        std::unique_ptr<tflite::ModelT> native(model->UnPack());
        auto &tensor = native->subgraphs[0]->tensors[input_index];
        assert(tensor->quantization && !tensor->quantization->zero_point.empty());
        tensor->type = type;
        tensor->quantization->zero_point[0] = zero;
        flatbuffers::DefaultAllocator allocator;
        flatbuffers::FlatBufferBuilder builder(1024, &allocator);
        tflite::FinishModelBuffer(builder, tflite::Model::Pack(builder, native.get()));
        flatbuffers::Verifier check(builder.GetBufferPointer(), builder.GetSize());
        assert(tflite::VerifyModelBuffer(check));
        const auto *changed = tflite::GetModel(builder.GetBufferPointer());
        assert(evl_tflite_tensor_quantization(changed, changed->subgraphs()->Get(0), input_index) == expected);
    };
    check_zero(tflite::TensorType_INT8, -128, true);
    check_zero(tflite::TensorType_INT8, 127, true);
    check_zero(tflite::TensorType_INT8, -129, false);
    check_zero(tflite::TensorType_INT8, 128, false);
    check_zero(tflite::TensorType_UINT8, 0, true);
    check_zero(tflite::TensorType_UINT8, 255, true);
    check_zero(tflite::TensorType_UINT8, -1, false);
    check_zero(tflite::TensorType_UINT8, 256, false);
    check_zero(tflite::TensorType_INT32, INT64_C(4294967296), false);
    std::printf("VISION_LIBS_S2_TFLITE_QUANTIZATION_PASS legacy=%zu rejected=%zu\n", legacy, rejected);
}
