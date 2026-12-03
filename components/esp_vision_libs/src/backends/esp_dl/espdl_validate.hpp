/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "espdl_generated.h"
#include <climits>
#include <cmath>
#include <cstring>

/* Structural verification must precede these semantic checks. They cover the
 * fields consumed before module construction; individual operator constraints
 * are additionally checked by the pinned backend. */
static bool evl_espdl_name(const flatbuffers::String *s)
{
    return s && s->size() && !std::memchr(s->data(), 0, s->size());
}
static size_t evl_espdl_element(espdl::TensorDataType type)
{
    switch (type) {
    case espdl::TensorDataType::INT8:
    case espdl::TensorDataType::UINT8:
    case espdl::TensorDataType::BOOL:
        return 1;
    case espdl::TensorDataType::INT16:
    case espdl::TensorDataType::UINT16:
    case espdl::TensorDataType::FLOAT16:
        return 2;
    case espdl::TensorDataType::INT32:
    case espdl::TensorDataType::UINT32:
    case espdl::TensorDataType::FLOAT:
        return 4;
    case espdl::TensorDataType::INT64:
    case espdl::TensorDataType::UINT64:
    case espdl::TensorDataType::DOUBLE:
        return 8;
    default:
        return 0;
    }
}
static bool evl_espdl_exponents(const flatbuffers::Vector<int64_t> *e)
{
    if (!e || !e->size()) {
        return false;
    }
    for (int64_t v : *e) {
        if (v < -126 || v > 126) {
            return false;
        }
    }
    return true;
}
static bool evl_espdl_value(const espdl::ValueInfo *v)
{
    if (!v || !evl_espdl_name(v->name()) || !v->value_info_type()) {
        return false;
    }
    const auto *t = v->value_info_type()->value_as_tensor_type();
    if (!t || !t->shape() || !t->shape()->dim() || !t->shape()->dim()->size()) {
        return false;
    }
    size_t bytes = evl_espdl_element(t->elem_type());
    if (!bytes) {
        return false;
    }
    for (const auto *d : *t->shape()->dim()) {
        if (!d || !d->value() || d->value()->dim_type() != espdl::DimensionValueType::VALUE) {
            return false;
        }
        const int64_t n = d->value()->dim_value();
        if (n <= 0 || n > INT_MAX || size_t(n) > size_t(INT_MAX) / bytes) {
            return false;
        }
        bytes *= size_t(n);
    }
    return t->elem_type() == espdl::TensorDataType::FLOAT || evl_espdl_exponents(v->exponents());
}
static bool evl_espdl_parameter(const espdl::Tensor *t)
{
    if (!t || !evl_espdl_name(t->name()) || !t->dims() || t->data_location() != espdl::DataLocation::DEFAULT) {
        return false;
    }
    size_t bytes = evl_espdl_element(t->data_type());
    if (!bytes) {
        return false;
    }
    for (int64_t n : *t->dims()) {
        if (n <= 0 || n > INT_MAX || size_t(n) > size_t(INT_MAX) / bytes) {
            return false;
        }
        bytes *= size_t(n);
    }
    if (!t->raw_data() || t->raw_data()->size() < ((bytes + 15) / 16)) {
        return false;
    }
    return t->data_type() == espdl::TensorDataType::FLOAT || t->data_type() == espdl::TensorDataType::INT64 || evl_espdl_exponents(t->exponents());
}
static bool evl_espdl_semantics(const espdl::Model *model)
{
    const auto *g = model ? model->graph() : nullptr;
    if (!g || !g->node() || !g->node()->size() || !g->input() || !g->input()->size() || !g->output() || !g->output()->size()) {
        return false;
    }
    for (const auto *v : *g->input()) {
        if (!evl_espdl_value(v)) {
            return false;
        }
    }
    for (const auto *v : *g->output()) {
        if (!evl_espdl_value(v)) {
            return false;
        }
    }
    if (g->value_info()) {
        for (const auto *v : *g->value_info()) {
            if (v && v->name() && !v->name()->size()) {
                continue;
            }
            if (!evl_espdl_value(v)) {
                return false;
            }
        }
    }
    if (g->initializer()) {
        for (const auto *t : *g->initializer()) {
            if (!evl_espdl_parameter(t)) {
                return false;
            }
        }
    }
    for (const auto *n : *g->node()) {
        if (!n || !evl_espdl_name(n->name()) || !evl_espdl_name(n->op_type()) || !n->input() || !n->output() || !n->output()->size()) {
            return false;
        }
        for (const auto *v : *n->input()) {
            if (!v || std::memchr(v->data(), 0, v->size())) {
                return false;
            }
        }
        for (const auto *v : *n->output()) {
            if (!evl_espdl_name(v)) {
                return false;
            }
        }
        if (n->attribute()) {
            for (const auto *a : *n->attribute()) {
                if (!a || !evl_espdl_name(a->name())) {
                    return false;
                }
                switch (a->attr_type()) {
                case espdl::AttributeType::INT:
                    if (!a->i()) {
                        return false;
                    }
                    break;
                case espdl::AttributeType::FLOAT:
                    if (!a->f() || !std::isfinite(a->f()->f())) {
                        return false;
                    }
                    break;
                case espdl::AttributeType::STRING:
                    if (!a->s()) {
                        return false;
                    }
                    break;
                case espdl::AttributeType::INTS:
                    if (!a->ints()) {
                        return false;
                    }
                    break;
                case espdl::AttributeType::FLOATS:
                    if (!a->floats()) {
                        return false;
                    }
                    for (float f : *a->floats()) {
                        if (!std::isfinite(f)) {
                            return false;
                        }
                    }
                    break;
                default:
                    return false;
                }
            }
        }
    }
    return true;
}
