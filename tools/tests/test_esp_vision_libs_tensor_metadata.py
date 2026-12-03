# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Preserve public ESP-DL metadata across vendor tensor-vector replacement."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from test_jpeg_validation import function

ROOT = Path(__file__).resolve().parents[2]
LIBS = ROOT / 'components/esp_vision_libs'
HARNESS = r'''
#include "espdl_backend.hpp"
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
namespace dl {
class Model {};
enum {DATA_TYPE_FLOAT,DATA_TYPE_INT8,DATA_TYPE_UINT8,DATA_TYPE_INT16,DATA_TYPE_UINT16,DATA_TYPE_INT32};
struct TensorBase {
    std::vector<int> shape;
    int dtype=DATA_TYPE_INT8;
    struct { bool is_per_channel() const {return false;} } exponent;
    int get_exponent() const {return -2;}
    size_t get_bytes() const {size_t n=1;for(auto d:shape)n*=d;return n;}
    void *get_element_ptr() {return this;}
};
}
static bool reject_allocation;
static size_t live_allocations;
esp_vision_libs_status_t evl_model_alloc(esp_vision_libs_model_t,size_t bytes,size_t,void **out,bool) {
    if(reject_allocation)return ESP_VISION_LIBS_NO_MEMORY;
    *out=std::malloc(bytes);assert(*out);++live_allocations;return ESP_VISION_LIBS_OK;
}
extern "C" esp_vision_libs_status_t evl_free(esp_vision_libs_context_t,void *p) {
    std::free(p);--live_allocations;return ESP_VISION_LIBS_OK;
}
// Other virtual operations are outside this metadata/destructor fixture.
esp_vision_libs_status_t evl_model_backend::image(esp_vision_libs_model_t,const esp_vision_libs_image_view_t*) {return ESP_VISION_LIBS_UNSUPPORTED;}
bool evl_espdl_backend::aliases(const void*,size_t) const {return false;}
esp_vision_libs_status_t evl_espdl_backend::initialize(esp_vision_libs_model_t) {return ESP_VISION_LIBS_UNSUPPORTED;}
esp_vision_libs_status_t evl_espdl_backend::run(esp_vision_libs_execution_mode_t) {return ESP_VISION_LIBS_UNSUPPORTED;}
esp_vision_libs_status_t evl_espdl_backend::profile(esp_vision_libs_model_profile_t*,esp_vision_libs_module_profile_buffer_t*) {return ESP_VISION_LIBS_UNSUPPORTED;}
'''
CASES = r'''
int main() {
    const std::string input_name="input",output_name="logits";
    dl::TensorBase input,output;
    input.shape={1,224,224,3};output.shape={1,1000};
    evl_tensor inputs[1],outputs[1];
    esp_vision_libs_model model;
    model.inputs=inputs;model.outputs=outputs;
    model.info.input_count=model.info.output_count=1;
    assert(describe(input_name,&input,inputs[0])==ESP_VISION_LIBS_OK);
    assert(describe(output_name,&output,outputs[0])==ESP_VISION_LIBS_OK);
    const auto *vendor_input=input.shape.data(),*vendor_output=output.shape.data();
    {
        evl_espdl_backend backend;
        reject_allocation=true;
        assert(preserve_dimensions(&model,&backend.tensor_dimensions)==ESP_VISION_LIBS_NO_MEMORY);
        assert(!backend.tensor_dimensions&&live_allocations==0);
        assert(inputs[0].info.dimensions==vendor_input&&outputs[0].info.dimensions==vendor_output);
        reject_allocation=false;
        assert(preserve_dimensions(&model,&backend.tensor_dimensions)==ESP_VISION_LIBS_OK);
        const auto *borrowed_input=inputs[0].info.dimensions,*borrowed_output=outputs[0].info.dimensions;
        assert(borrowed_input!=vendor_input&&borrowed_output!=vendor_output);
        // Match GEMM's temporary rank growth and replace both vendor vectors.
        std::vector<int>{1,1,1,1000}.swap(output.shape);
        output.shape={1,1000};
        std::vector<int>{1,224,224,3}.swap(input.shape);
        assert(input.shape.data()!=vendor_input&&output.shape.data()!=vendor_output);
        assert(inputs[0].info.dimensions==borrowed_input&&outputs[0].info.dimensions==borrowed_output);
        assert(borrowed_input[0]==1&&borrowed_input[1]==224&&borrowed_input[2]==224&&borrowed_input[3]==3);
        assert(borrowed_output[0]==1&&borrowed_output[1]==1000);
        assert(outputs[0].info.rank==2&&outputs[0].info.size_bytes==1000);
        assert(*outputs[0].info.quantization.exponents==-2);
    }
    assert(live_allocations==0);
}
'''


class EspVisionLibsTensorMetadataTests(unittest.TestCase):
    def test_vendor_reshape_keeps_borrowed_dimensions_and_unload_releases_storage(self):
        compiler = shutil.which('c++')
        if not compiler:
            self.skipTest('C++ compiler unavailable')
        source = (LIBS / 'src/backends/esp_dl/espdl_backend.cpp').read_text()
        code = ''.join(function(source, signature) for signature in (
            'static esp_vision_libs_status_t describe(',
            'static esp_vision_libs_status_t preserve_dimensions(',
            'evl_espdl_backend::~evl_espdl_backend('))
        with tempfile.TemporaryDirectory(prefix='tensor-metadata-') as directory:
            path = Path(directory)
            (path / 'metadata.cpp').write_text(HARNESS + code + CASES)
            binary = path / 'metadata'
            includes = [LIBS / 'include', LIBS / 'src/model', LIBS / 'src',
                        LIBS / 'src/port', LIBS / 'src/backends/esp_dl',
                        ROOT / 'tools/tests/vision_libs_s2/preprocess_stubs']
            args = [compiler, '-std=c++17', '-O1', '-Wall', '-Wextra', '-Werror',
                    '-DCONFIG_ESP_VISION_LIBS_ESPDL=1',
                    '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
            args += [item for include in includes for item in ('-I', str(include))]
            result = subprocess.run(args + [str(path / 'metadata.cpp'), '-o', str(binary)],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([binary], capture_output=True, text=True, timeout=20,
                                    env=dict(os.environ, ASAN_OPTIONS='detect_leaks=1', UBSAN_OPTIONS='halt_on_error=1'))
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
