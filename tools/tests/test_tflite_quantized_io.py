# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Run the firmware tensor metadata adapter with real Libs tensor descriptors."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class TensorMeta(unittest.TestCase):
    def test_only_scalar_io(self):
        binding = (ROOT / "modules/py_tflite.cpp").read_text()
        adapter = binding[binding.index("static void tflite_tensor_meta("):
                          binding.index("static mp_obj_t tflite_process_input(")]
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "tensor_meta"
            subprocess.run(["c++", "-std=c++14", "-I", str(ROOT / "components/esp_vision_libs/include"),
                            "-x", "c++", "-", "-o", str(binary)], check=True, text=True,
                           input=STUBS + adapter + CASES)
            subprocess.run([binary], check=True)


STUBS = r"""
#include <cassert>
#include <initializer_list>
#include <cmath>
#include <cstdint>
#include "esp_vision_libs/model/tensor.h"
struct mp_obj_tuple_t { double items[1]; };
struct py_tflite_model_obj_t { struct Owner { int model; } *owner; };
static esp_vision_libs_tensor_info_t port{};
static mp_obj_tuple_t tuples[5];
static int used;
static mp_obj_tuple_t *mp_obj_new_tuple(size_t, void *) { return &tuples[used++]; }
#define MP_OBJ_TO_PTR(p) (p)
#define MP_OBJ_FROM_PTR(p) 0
#define MP_ERROR_TEXT(t) t
#define mp_raise_ValueError(t) throw t
#define mp_obj_new_int(x) (x)
#define mp_obj_new_float(x) (x)
#define tflite_dtype_char(x) 'b'
#define py_libs_check(x) x
#define esp_vision_libs_model_get_tensor_info(m,dir,i,t) (*(t) = port)
"""

CASES = r"""
int main() {
    float scales[] = {0.25f, 0.5f};
    int32_t zeros[] = {-7, 3};
    auto &q = port.quantization;
    for (auto dir : {ESP_VISION_LIBS_INPUT, ESP_VISION_LIBS_OUTPUT}) {
        auto run = [&](bool valid, float scale = 1, int zero = 0) {
            used = 0;
            mp_obj_tuple_t *shape, *s, *z, *type;
            try {
                tflite_tensor_meta(nullptr, dir, 1, &shape, &s, &z, &type);
                assert(valid && s->items[0] == scale && z->items[0] == zero);
            } catch (const char *) { assert(!valid); }
        };
        q = {};
        run(true);
        q.kind = ESP_VISION_LIBS_QUANT_AFFINE;
        q.count = 2; q.axis = 0; q.scales = scales; q.zero_points = zeros;
        run(false);
        q.count = 1; run(false);
        q.axis = -1;
        run(true, 0.25f, -7);
        for (float f : {0.0f, -1.0f, NAN, INFINITY}) {
            scales[0] = f;
            run(false);
        }
        scales[0] = 0.25f;
        q.scales = nullptr;
        run(false);
        q.scales = scales; q.zero_points = nullptr;
        run(false);
        q = {}; q.count = 1; run(false);
        q.kind = ESP_VISION_LIBS_QUANT_POWER_OF_TWO;
        run(false);
    }
}
"""
