/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "espdl_generated.h"
#include "espdl_ops_validate.hpp"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>
static bool verified(const uint8_t *data, size_t bytes)
{
    flatbuffers::Verifier verifier(data, bytes);
    return espdl::VerifyModelBuffer(verifier);
}
static bool semantics(const uint8_t *data)
{
    const auto *model = espdl::GetModel(data);
    return evl_espdl_semantics(model) && evl_supported_operators(model) && evl_graph_operations(model);
}
static void reject_integer_mutation(const uint8_t *payload, size_t length, const void *field, int64_t value)
{
    const size_t offset = static_cast<const uint8_t *>(field) - payload;
    assert(offset + sizeof(value) <= length);
    std::vector<uint8_t> corrupt(payload, payload + length);
    std::memcpy(corrupt.data() + offset, &value, sizeof(value));
    assert(verified(corrupt.data(), corrupt.size()));
    assert(!semantics(corrupt.data()));
}
int main(int argc, char **argv)
{
    assert(argc > 1);
    bool conv = false, transpose = false, reshape = false, split = false, unknown = false, constant = false;
    for (int i = 1; i < argc; ++i) {
        std::ifstream stream(argv[i], std::ios::binary);
        assert(stream.good());
        std::vector<uint8_t> model((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
        assert(model.size() > 80 && std::memcmp(model.data(), "EDL2", 4) == 0);
        uint32_t mode = 1, length = 0;
        std::memcpy(&mode, model.data() + 4, 4);
        std::memcpy(&length, model.data() + 8, 4);
        assert(mode == 0 && length <= model.size() - 16);
        const auto *payload = model.data() + 16;
        assert(verified(payload, length));
        assert(semantics(payload));
        const auto *graph = espdl::GetModel(payload)->graph();
        for (const auto *node : *graph->node()) {
            if (!unknown) {
                std::vector<uint8_t> altered(payload, payload + length);
                const size_t offset = reinterpret_cast<const uint8_t *>(node->op_type()->data()) - payload;
                altered[offset] = '?';
                assert(verified(altered.data(), altered.size()) && !semantics(altered.data()));
                unknown = true;
            }
            if (!conv && node->op_type()->str() == "Conv") {
                const auto *strides = evl_attribute(node, "strides");
                assert(strides && strides->ints() && strides->ints()->size());
                reject_integer_mutation(payload, length, strides->ints()->Data(), 0);
                conv = true;
            }
            if (!transpose && node->op_type()->str() == "Transpose") {
                const auto *perm = evl_attribute(node, "perm");
                if (perm && perm->ints() && perm->ints()->size() >= 2) {
                    reject_integer_mutation(payload, length, perm->ints()->Data() + sizeof(int64_t), perm->ints()->Get(0));
                    transpose = true;
                }
            }
            if ((!reshape && node->op_type()->str() == "Reshape") || (!split && node->op_type()->str() == "Split")) {
                const auto *initializers = graph->initializer();
                assert(initializers);
                const auto name = node->input()->Get(1)->string_view();
                const auto found = std::find_if(initializers->begin(), initializers->end(), [name](const auto * tensor) {
                    return tensor->name()->string_view() == name;
                });
                assert(found != initializers->end());
                const auto *parameter = *found;
                assert(parameter->raw_data());
                const auto *data = reinterpret_cast<const int64_t *>(parameter->raw_data()->Data());
                if (node->op_type()->str() == "Reshape") {
                    reject_integer_mutation(payload, length, data, 0);
                    std::vector<uint8_t> altered(payload, payload + length);
                    const size_t offset = reinterpret_cast<const uint8_t *>(data) - payload;
                    const int64_t negative = -1;
                    std::memcpy(altered.data() + offset, &negative, 8);
                    std::memcpy(altered.data() + offset + 8, &negative, 8);
                    assert(verified(altered.data(), altered.size()) && !semantics(altered.data()));
                    reshape = true;
                } else {
                    reject_integer_mutation(payload, length, data, data[0] + 1);
                    split = true;
                }
            }
        }
        if (!constant && graph->initializer() && graph->initializer()->size()) {
            const auto *parameter = graph->initializer()->Get(0);
            std::vector<uint8_t> altered(payload, payload + length);
            const size_t offset = reinterpret_cast<const uint8_t *>(parameter->raw_data()) - payload;
            const uint32_t zero = 0;
            std::memcpy(altered.data() + offset, &zero, sizeof(zero));
            assert(verified(altered.data(), altered.size()) && !semantics(altered.data()));
            constant = true;
        }

        for (const size_t truncated : {
                    size_t(1), size_t(4), size_t(8), size_t(16), size_t(64)
                }) {
            assert(!verified(payload, truncated));
        }
        std::vector<uint8_t> corrupt(payload, payload + length);
        std::memset(corrupt.data(), 0xff, 4);
        assert(!verified(corrupt.data(), corrupt.size()));
        corrupt.assign(payload, payload + length);
        uint32_t root = 0;
        std::memcpy(&root, corrupt.data(), 4);
        assert(root <= corrupt.size() - 4);
        std::memset(corrupt.data() + root, 0x7f, 4);
        assert(!verified(corrupt.data(), corrupt.size()));
        std::printf("S2_VERIFIER_PASS %s\n", argv[i]);
    }
    assert(conv && transpose && reshape && split && unknown && constant);
    puts("S2_SEMANTIC_CORPUS_PASS");
    return 0;
}
