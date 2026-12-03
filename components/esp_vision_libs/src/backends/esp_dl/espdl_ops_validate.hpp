/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "espdl_validate.hpp"
#include <algorithm>

#include <string_view>
#include <unordered_map>
#include <unordered_set>

static std::string_view evl_graph_name(const flatbuffers::String *name)
{
    return {name->data(), name->size()};
}

struct evl_graph_index {
    std::unordered_map<std::string_view, const espdl::Tensor *> parameters;
    std::unordered_map<std::string_view, const espdl::ValueInfo *> values;
};

static const espdl::Tensor *evl_parameter(const evl_graph_index &graph, const flatbuffers::String *name)
{
    const auto found = graph.parameters.find(evl_graph_name(name));
    return found == graph.parameters.end() ? nullptr : found->second;
}
struct evl_shape {
    int64_t dim[8] {};
    size_t rank = 0;
    int64_t elements = 1;
};
static bool evl_shape_of(const evl_graph_index &g, const flatbuffers::String *name, evl_shape &s)
{
    const auto *p = evl_parameter(g, name);
    s = {};
    if (p) {
        if (p->dims()->size() > 8) {
            return false;
        }
        for (int64_t d : *p->dims()) {
            s.dim[s.rank++] = d;
            s.elements *= d;
        }
        return true;
    }
    const auto entry = g.values.find(evl_graph_name(name));
    const auto *found = entry == g.values.end() ? nullptr : entry->second;
    if (!found || !found->value_info_type() || !found->value_info_type()->value_as_tensor_type()) {
        return false;
    }
    const auto *dims = found->value_info_type()->value_as_tensor_type()->shape()->dim();
    if (dims->size() > 8) {
        return false;
    }
    for (const auto *d : *dims) {
        const auto n = d->value()->dim_value();
        s.dim[s.rank++] = n;
        s.elements *= n;
    }
    return true;
}
static const espdl::Attribute *evl_attribute(const espdl::Node *n, const char *name)
{
    if (n->attribute()) {
        for (const auto *a : *n->attribute()) {
            if (!std::strcmp(a->name()->c_str(), name)) {
                return a;
            }
        }
    }
    return nullptr;
}
static bool evl_integer_attribute(const espdl::Node *n, const char *name, int64_t fallback, int64_t &value)
{
    const auto *a = evl_attribute(n, name);
    value = fallback;
    if (!a) {
        return true;
    }
    if (a->attr_type() != espdl::AttributeType::INT || !a->i()) {
        return false;
    }
    value = a->i()->i();
    return value >= INT_MIN && value <= INT_MAX;
}
static bool evl_vector_attribute(const espdl::Node *n, const char *name, size_t length, int minimum, bool required = true)
{
    const auto *a = evl_attribute(n, name);
    if (!a) {
        return !required;
    }
    if (a->attr_type() != espdl::AttributeType::INTS || !a->ints() || a->ints()->size() != length) {
        return false;
    }
    for (int64_t v : *a->ints()) {
        if (v < minimum || v > INT_MAX) {
            return false;
        }
    }
    return true;
}
static bool evl_int64_parameter(const evl_graph_index &g, const flatbuffers::String *name, const int64_t **data, size_t *count)
{
    const auto *p = evl_parameter(g, name);
    evl_shape s;
    if (!p || p->data_type() != espdl::TensorDataType::INT64 || !evl_shape_of(g, name, s)) {
        return false;
    }
    *data = reinterpret_cast<const int64_t *>(p->raw_data()->Data());
    *count = s.elements;
    return true;
}
static bool evl_known_operator(const char *op)
{
    static const char *names[] = {"Add", "AveragePool", "Clip", "Concat", "Conv", "Exp", "Gelu", "Gemm", "GlobalAveragePool", "HardSigmoid", "HardSwish", "InsertZeros", "MatMul", "MaxPool", "Mul", "QuantizeLinear", "ReduceMean", "RequantizeLinear", "Reshape", "Resize", "Sigmoid", "Slice", "Softmax", "Split", "Squeeze", "Swish", "Transpose", "Relu", "Identity", "Flatten"};
    for (const char *name : names) {
        if (!std::strcmp(op, name)) {
            return true;
        }
    }
    return false;
}
static bool evl_supported_operators(const espdl::Model *model)
{
    for (const auto *n : *model->graph()->node()) {
        if (!evl_known_operator(n->op_type()->c_str())) {
            return false;
        }
    }
    return true;
}
static bool evl_operator_semantics(const evl_graph_index &g, const espdl::Node *n)
{
    const char *op = n->op_type()->c_str();
    const auto inputs = n->input()->size(), outputs = n->output()->size();
    if (!inputs || inputs > 8 || !outputs) {
        return false;
    }
    evl_shape a, b, o;
    if (!evl_shape_of(g, n->input()->Get(0), a) || !a.rank || !evl_shape_of(g, n->output()->Get(0), o)) {
        return false;
    }
    for (const auto *name : *n->input()) {
        evl_shape unused;
        if (name->size() && !evl_shape_of(g, name, unused)) {
            return false;
        }
    }
    for (const auto *name : *n->output()) {
        evl_shape unused;
        if (!evl_shape_of(g, name, unused)) {
            return false;
        }
    }
    auto is = [&](const char *s) {
        return !std::strcmp(op, s);
    };
    if (is("Conv") || is("MaxPool") || is("AveragePool")) {
        if (a.rank != 3 && a.rank != 4) {
            return false;
        }
        const size_t spatial = a.rank - 2;
        if (!evl_vector_attribute(n, "kernel_shape", spatial, 1) || !evl_vector_attribute(n, "strides", spatial, 1) ||
                !evl_vector_attribute(n, "pads", 2 * spatial, 0) || !evl_vector_attribute(n, "dilations", spatial, 1, false)) {
            return false;
        }
        if (is("Conv")) {
            int64_t group;
            if (inputs < 2 || inputs > 3 || !evl_shape_of(g, n->input()->Get(1), b) || b.rank != a.rank ||
                    !evl_integer_attribute(n, "group", 1, group) || (group != 1 && group != a.dim[a.rank - 1])) {
                return false;
            }
            if (group == 1 && b.dim[b.rank - 2] != a.dim[a.rank - 1]) {
                return false;
            }
        } else if (inputs != 1) {
            return false;
        }
        return true;
    }
    if (is("Transpose")) {
        if (inputs != 1) {
            return false;
        }
        const auto *p = evl_attribute(n, "perm");
        if (!p) {
            return true;
        }
        if (p->attr_type() != espdl::AttributeType::INTS || p->ints()->size() != a.rank) {
            return false;
        }
        unsigned seen = 0;
        for (int64_t v : *p->ints()) {
            if (v < 0) {
                v += a.rank;
            }
            if (v < 0 || size_t(v) >= a.rank || (seen & (1u << v))) {
                return false;
            }
            seen |= 1u << v;
        }
        return true;
    }
    if (is("Concat")) {
        int64_t axis;
        if (inputs < 2 || !evl_integer_attribute(n, "axis", -999, axis)) {
            return false;
        }
        if (axis < 0) {
            axis += a.rank;
        }
        if (axis < 0 || size_t(axis) >= a.rank) {
            return false;
        }
        int64_t sum = 0;
        for (const auto *name : *n->input()) {
            if (!evl_shape_of(g, name, b) || b.rank != a.rank) {
                return false;
            }
            for (size_t d = 0; d < a.rank; ++d) {
                if (d != size_t(axis) && a.dim[d] != b.dim[d]) {
                    return false;
                }
            }
            sum += b.dim[axis];
        }
        return o.rank == a.rank && o.dim[axis] == sum;
    }
    if (is("Reshape")) {
        const int64_t *values;
        size_t count;
        if (inputs != 2 || !evl_int64_parameter(g, n->input()->Get(1), &values, &count) || !count || count > 8) {
            return false;
        }
        int64_t product = 1;
        bool inferred = false;
        for (size_t i = 0; i < count; ++i) {
            const int64_t v = values[i];
            /* Zero dimensions make the vendor mutate the parameter buffer.
             * Reject this optional format so BORROW remains immutable. */
            if (v == -1 && !inferred) {
                inferred = true;
                continue;
            }
            if (v <= 0 || v > INT_MAX || product > INT_MAX / v) {
                return false;
            }
            product *= v;
        }
        return o.elements == a.elements && (inferred ? a.elements % product == 0 : a.elements == product);
    }
    if (is("Split")) {
        int64_t axis;
        if (!evl_integer_attribute(n, "axis", 0, axis)) {
            return false;
        }
        if (axis < 0) {
            axis += a.rank;
        }
        if (axis < 0 || size_t(axis) >= a.rank) {
            return false;
        }
        if (inputs != 2) {
            return false;
        }
        const int64_t *values;
        size_t count;
        if (!evl_int64_parameter(g, n->input()->Get(1), &values, &count) || count != outputs) {
            return false;
        }
        int64_t sum = 0;
        for (size_t i = 0; i < count; ++i) {
            if (values[i] <= 0 || values[i] > INT_MAX) {
                return false;
            }
            sum += values[i];
        }
        return sum == a.dim[axis];
    }
    if (is("MatMul")) {
        if (inputs != 2 || !evl_shape_of(g, n->input()->Get(1), b) || !b.rank || a.rank > 4 || b.rank > 4) {
            return false;
        }
        if (a.dim[a.rank - 1] != b.dim[b.rank == 1 ? 0 : b.rank - 2]) {
            return false;
        }
        const size_t batches = std::max(a.rank, b.rank) > 2 ? std::max(a.rank, b.rank) - 2 : 0;
        for (size_t i = 0; i < batches; ++i) {
            const int64_t x = a.rank >= i + 3 ? a.dim[a.rank - i - 3] : 1, y = b.rank >= i + 3 ? b.dim[b.rank - i - 3] : 1;
            if (x != y && x != 1 && y != 1) {
                return false;
            }
        }
        return true;
    }
    if (is("Gemm")) {
        int64_t ta, tb;
        return inputs >= 2 && inputs <= 3 && evl_shape_of(g, n->input()->Get(1), b) && b.rank == 4 && b.dim[0] == 1 && b.dim[1] == 1 && b.dim[2] == a.dim[a.rank - 1] &&
               evl_integer_attribute(n, "transA", 0, ta) && ta == 0 && evl_integer_attribute(n, "transB", 0, tb) && tb == 0;
    }
    if (is("InsertZeros")) {
        return inputs == 1 && a.rank >= 3 && evl_vector_attribute(n, "stride", 2, 1) && evl_vector_attribute(n, "output_padding", 2, 0);
    }
    if (is("Resize")) {
        if (a.rank != 3 && a.rank != 4) {
            return false;
        }
        if (inputs < 3 || inputs > 4) {
            return false;
        }
        const auto *p = evl_parameter(g, n->input()->Get(inputs == 4 && n->input()->Get(3)->size() ? 3 : 2));
        evl_shape ps;
        if (!p || !evl_shape_of(g, p->name(), ps) || size_t(ps.elements) < a.rank) {
            return false;
        }
        if (p->data_type() == espdl::TensorDataType::FLOAT) {
            auto *v = reinterpret_cast<const float *>(p->raw_data()->Data());
            for (size_t i = 0; i < a.rank; ++i) {
                if (!std::isfinite(v[i]) || v[i] <= 0 || double(v[i]) * a.elements > INT_MAX) {
                    return false;
                }
            }
        } else if (p->data_type() == espdl::TensorDataType::INT64) {
            auto *v = reinterpret_cast<const int64_t *>(p->raw_data()->Data());
            for (size_t i = 0; i < a.rank; ++i) {
                if (v[i] <= 0 || v[i] > INT_MAX) {
                    return false;
                }
            }
        } else {
            return false;
        }
        return true;
    }
    if (is("Slice") || is("Squeeze") || is("ReduceMean")) {
        if (inputs < 2) {
            return false;
        }
        for (size_t i = 1; i < inputs; ++i) {
            const int64_t *v;
            size_t count;
            if (!evl_int64_parameter(g, n->input()->Get(i), &v, &count) || count > a.rank) {
                return false;
            }
        }
        if (is("Slice")) {
            if (inputs < 3 || inputs > 5) {
                return false;
            }
            const int64_t *starts,*ends;
            size_t ns, ne;
            evl_int64_parameter(g, n->input()->Get(1), &starts, &ns);
            evl_int64_parameter(g, n->input()->Get(2), &ends, &ne);
            if (ns != ne) {
                return false;
            }
            if (inputs >= 4) {
                const int64_t *axes;
                size_t count;
                evl_int64_parameter(g, n->input()->Get(3), &axes, &count);
                if (count != ns) {
                    return false;
                }
                for (size_t j = 0; j < count; ++j) {
                    if (axes[j] < -int64_t(a.rank) || axes[j] >= int64_t(a.rank)) {
                        return false;
                    }
                }
            }
            if (inputs == 5) {
                const int64_t *steps;
                size_t count;
                evl_int64_parameter(g, n->input()->Get(4), &steps, &count);
                if (count != ns) {
                    return false;
                }
                for (size_t j = 0; j < count; ++j) {
                    if (!steps[j]) {
                        return false;
                    }
                }
            }
        } else {
            const int64_t *axes;
            size_t count;
            evl_int64_parameter(g, n->input()->Get(1), &axes, &count);
            for (size_t i = 0; i < count; ++i) {
                int64_t axis = axes[i];
                if (axis < 0) {
                    axis += a.rank;
                }
                if (axis < 0 || size_t(axis) >= a.rank) {
                    return false;
                }
            }
        }
        return true;
    }
    if (is("Softmax") || is("Flatten")) {
        int64_t axis;
        if (!evl_integer_attribute(n, "axis", -1, axis)) {
            return false;
        }
        return inputs == 1 && axis >= -int64_t(a.rank) && axis < int64_t(a.rank);
    }
    if (is("Add") || is("Mul")) {
        if (inputs != 2 || !evl_shape_of(g, n->input()->Get(1), b)) {
            return false;
        }
        for (size_t i = 0; i < std::min(a.rank, b.rank); ++i) {
            const auto x = a.dim[a.rank - i - 1], y = b.dim[b.rank - i - 1];
            if (x != y && x != 1 && y != 1 && a.elements != b.elements) {
                return false;
            }
        }
        return true;
    }
    if (is("QuantizeLinear") || is("RequantizeLinear")) {
        return inputs == 3;
    }
    if (is("Clip")) {
        return inputs >= 1 && inputs <= 3;
    }
    return inputs == 1;
}
static bool evl_graph_operations(const espdl::Model *model)
{
    const auto *g = model->graph();
    evl_graph_index index;
    if (g->initializer()) {
        index.parameters.reserve(g->initializer()->size());
        for (const auto *parameter : *g->initializer()) {
            index.parameters.emplace(evl_graph_name(parameter->name()), parameter);
        }
    }
    index.values.reserve(size_t(g->input()->size()) + g->output()->size() +
                         (g->value_info() ? g->value_info()->size() : 0));
    for (const auto *values : {
                g->input(), g->output(), g->value_info()
            }) {
        if (values) {
            for (const auto *value : *values) {
                index.values.emplace(evl_graph_name(value->name()), value);
            }
        }
    }

    std::unordered_set<std::string_view> seen_nodes, available;
    seen_nodes.reserve(g->node()->size());
    available.reserve(size_t(g->input()->size()) + g->node()->size());
    for (const auto *input : *g->input()) {
        available.insert(evl_graph_name(input->name()));
    }
    for (const auto *node : *g->node()) {
        if (!seen_nodes.insert(evl_graph_name(node->name())).second ||
                !evl_operator_semantics(index, node)) {
            return false;
        }
        // Preserve dependency order before entering the loader's sort.
        for (const auto *input : *node->input()) {
            if (input->size() && !evl_parameter(index, input) && !available.count(evl_graph_name(input))) {
                return false;
            }
        }
        for (const auto *output : *node->output()) {
            if (evl_parameter(index, output) || available.count(evl_graph_name(output))) {
                return false;
            }
        }
        for (const auto *output : *node->output()) {
            available.insert(evl_graph_name(output));
        }
    }
    return true;
}
