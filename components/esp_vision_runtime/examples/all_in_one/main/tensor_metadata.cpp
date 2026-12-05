/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "tensor_metadata.h"
#include "tensorflow/lite/schema/schema_generated.h"
#include "esp_heap_caps.h"
#include <cstdio>
#include <cstring>
#include <cmath>
/* Public FlatBuffer schema only. No interpreter, no private runtime model,
 * no Python. Parsing storage is freed before runtime loads the real backend. */
static bool parse(const uint8_t *data, size_t bytes, native_tensor_spec *out)
{
    flatbuffers::Verifier verifier(data, bytes);
    if (!tflite::VerifyModelBuffer(verifier)) {
        return false;
    }
    auto model = tflite::GetModel(data);
    if (!model->subgraphs() || model->subgraphs()->size() != 1) {
        return false;
    }
    auto graph = model->subgraphs()->Get(0);
    if (!graph->inputs() || !graph->tensors() || graph->inputs()->size() > 8 || !graph->inputs()->size()) {
        return false;
    }
    *out = {};
    out->count = graph->inputs()->size();
    for (size_t i = 0; i < out->count; ++i) {
        int index = graph->inputs()->Get(i);
        if (index < 0 || (size_t)index >= graph->tensors()->size()) {
            return false;
        }
        auto tensor = graph->tensors()->Get(index);
        auto shape = tensor->shape();
        if (!shape || shape->size() < 1 || shape->size() > 4) {
            return false;
        }
        auto &v = out->views[i];
        v.rank = shape->size();
        size_t bpp = 0;
        switch (tensor->type()) {
        case tflite::TensorType_INT8:
            v.dtype = 'b';
            bpp = 1;
            break;
        case tflite::TensorType_UINT8:
            v.dtype = 'B';
            bpp = 1;
            break;
        case tflite::TensorType_INT16:
            v.dtype = 'h';
            bpp = 2;
            break;
        case tflite::TensorType_UINT16:
            v.dtype = 'H';
            bpp = 2;
            break;
        case tflite::TensorType_INT32:
            v.dtype = 'i';
            bpp = 4;
            break;
        case tflite::TensorType_FLOAT32:
            v.dtype = 'f';
            bpp = 4;
            break;
        default:
            return false;
        }
        size_t n = bpp;
        for (size_t d = 0; d < v.rank; ++d) {
            v.shape[d] = shape->Get(d);
            if (v.shape[d] <= 0 || n > 38400 / (size_t)v.shape[d]) {
                return false;
            }
            n *= v.shape[d];
        }
        auto q = tensor->quantization();
        if (q && q->scale() && q->scale()->size()) {
            if (q->scale()->size() != 1 || !q->zero_point() || q->zero_point()->size() != 1) {
                return false;
            }
            v.scale = q->scale()->Get(0);
            int64_t zero = q->zero_point()->Get(0);
            if (!std::isfinite(v.scale) || v.scale <= 0 || zero < INT32_MIN || zero > INT32_MAX) {
                return false;
            }
            v.zero_point = (int32_t)zero;
        }
        v.offset = (out->bytes + 15) & ~size_t(15);
        v.bytes = n;
        if (v.offset > 38400 || n > 38400 - v.offset) {
            return false;
        }
        out->bytes = v.offset + n;
    }
    return true;
}
bool native_read_tensor_spec(const char *path, native_tensor_spec *spec)
{
    FILE *file = fopen(path, "rb");
    if (!file) {
        return false;
    }
    long size = 0;
    if (fseek(file, 0, SEEK_END) || (size = ftell(file)) <= 0 || size > 64 * 1024 * 1024 || fseek(file, 0, SEEK_SET)) {
        fclose(file);
        return false;
    }
    uint8_t *bytes = (uint8_t*)heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!bytes) {
        fclose(file);
        return false;
    }
    bool good = fread(bytes, 1, size, file) == (size_t)size;
    fclose(file);
    if (good) {
        good = parse(bytes, size, spec);
    }
    heap_caps_free(bytes);
    return good;
}
void native_fill_tensor_zero(const native_tensor_spec &spec, void *data)
{
    memset(data, 0, spec.bytes);
    for (size_t i = 0; i < spec.count; ++i) {
        const auto &v = spec.views[i];
        auto p = (uint8_t*)data + v.offset;
        for (size_t j = 0; j < v.bytes;) {
            switch (v.dtype) {
            case 'b':
            case 'B':
                p[j++] = (uint8_t)v.zero_point;
                break;
            case 'h':
            case 'H': {
                int16_t z = (int16_t)v.zero_point;
                memcpy(p + j, &z, 2);
                j += 2;
                break;
            }
            case 'i':
                memcpy(p + j, &v.zero_point, 4);
                j += 4;
                break;
            default:
                j += 4;
                break;
            }
        }
    }
}
