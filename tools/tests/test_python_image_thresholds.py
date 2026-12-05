# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Execute the production threshold conversion with GC allocation stand-ins."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from test_jpeg_validation import function

ROOT = Path(__file__).resolve().parents[2]
HARNESS = r'''
#include "esp_vision_libs/image/types.h"
#include "collections.h"
#include <assert.h>
#include <setjmp.h>
#include <stdlib.h>
#define PIXFORMAT_BINARY 1
#define PIXFORMAT_GRAYSCALE 2
#define PIXFORMAT_RGB565 3
struct image { int pixfmt; };
#define IM_MIN(a,b) ((a)<(b)?(a):(b))
#define MP_ERROR_TEXT(s) s
static const int mp_type_MemoryError = 1;
static jmp_buf error;
static int allocations;
static void *allocate(size_t n) { allocations++; void *p=malloc(n); assert(p); return p; }
#define m_new(T,n) ((T *)allocate(sizeof(T)*(n)))
_Noreturn static void mp_raise_msg(const int *type, const char *message) {
    (void)message; assert(type == &mp_type_MemoryError); longjmp(error, 1);
}
'''
CASES = r'''
int main(void) {
    list_t list = {0};
    list_lnk_t *nodes[33];
    for (size_t i=0; i<33; i++) {
        nodes[i]=calloc(1,sizeof(list_lnk_t)+sizeof(color_thresholds_list_lnk_data_t));
        assert(nodes[i]);
        if(i) nodes[i-1]->next=nodes[i]; else list.head=nodes[i];
        color_thresholds_list_lnk_data_t *v=(void *)nodes[i]->data;
        v->LMin=i; v->LMax=255; v->AMin=-128; v->AMax=127; v->BMin=-128; v->BMax=127;
    }
    esp_vision_libs_threshold_t scratch[32];
    struct image image={PIXFORMAT_GRAYSCALE};
    list.size=32; nodes[31]->next=NULL;
    esp_vision_libs_thresholds_t result=py_libs_thresholds(&list,false,scratch,&image);
    assert(result.items==scratch && result.count==32 && allocations==0);
    nodes[31]->next=nodes[32]; list.size=33;
    result=py_libs_thresholds(&list,true,scratch,&image);
    assert(result.items!=scratch && result.count==33 && result.invert && allocations==1);
    for(size_t i=0;i<33;i++) assert(result.items[i].low[0]==(int)i && result.items[i].high[0]==255);
    free((void *)result.items);
    image.pixfmt=PIXFORMAT_BINARY;
    result=py_libs_thresholds(&list,false,scratch,&image);
    assert(result.items[1].low[0]==1 && result.items[1].high[0]==1);
    assert(result.items[32].low[0]==1 && result.items[32].high[0]==0); /* Empty slot retained. */
    free((void *)result.items);
    image.pixfmt=PIXFORMAT_RGB565;
    result=py_libs_thresholds(&list,false,scratch,&image);
    assert(result.items[32].low[0]==32 && result.items[32].high[0]==100);
    assert(result.items[32].low[1]==-128 && result.items[32].high[2]==127);
    free((void *)result.items);
    list.size=SIZE_MAX;
    if(setjmp(error)==0) { py_libs_thresholds(&list,false,scratch,&image); abort(); }
    for(size_t i=0;i<33;i++) free(nodes[i]);
    return 0;
}
'''


class PythonImageThresholdTests(unittest.TestCase):
    def test_stack_and_gc_arrays_preserve_order_domains_and_empty_slots(self):
        cc = shutil.which('cc')
        if not cc:
            self.skipTest('C compiler unavailable')
        header = (ROOT / 'modules/image_compat/esp_vision_image_compat.h').read_text()
        start = header.index('typedef struct color_thresholds_list_lnk_data {')
        end = header.index('}color_thresholds_list_lnk_data_t;', start) + len('}color_thresholds_list_lnk_data_t;')
        conversion = function((ROOT / 'modules/py_libs.c').read_text(), 'esp_vision_libs_thresholds_t py_libs_thresholds(')
        with tempfile.TemporaryDirectory(prefix='python-thresholds-') as directory:
            work = Path(directory)
            source = work / 'conversion.c'
            source.write_text(HARNESS + header[start:end] + '\n' + conversion + CASES)
            binary = work / 'conversion'
            result = subprocess.run([cc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                                     '-fno-omit-frame-pointer', '-no-pie',
                                     '-I', str(ROOT / 'components/esp_vision_libs/include'),
                                     '-I', str(ROOT / 'modules/image_compat'), str(source), '-o', str(binary)],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([binary], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
