# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Execute production conversion/publication control with faults at Libs adapter boundaries.

Pixel algorithms and native resource cleanup are covered by the Libs contracts,
not these binding-only shims. GC-managed image buffers need no FB/UMM marks.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from test_image_io_lifetime import RUNTIME
from test_jpeg_validation import function

ROOT = Path(__file__).resolve().parents[2]

SHIMS = r'''
#include "esp_vision_libs/image/transform.h"
#include <math.h>
#define nlr_jump(value) nlr_raise(value)
#define mp_raise_ValueError(msg) nlr_raise((void *)(msg))
#define MP_ROM_NONE NULL
#define mp_const_none NULL
#define MP_OBJ_SENTINEL ((mp_obj_t)1)
#define MP_BUFFER_READ 1
#define MP_BUFFER_WRITE 2
#define MP_ARG_OBJ 1
#define MP_ARG_KW_ONLY 2
#define MP_ARG_INT 4
#define MP_ARG_BOOL 8
#define JPEG_SUBSAMPLING_AUTO 0
#define PIXFORMAT_INVALID 255
#define PIXFORMAT_GRAYSCALE 0
#define PIXFORMAT_RGB565 1
#define PIXFORMAT_BINARY 4
#define PIXFORMAT_JPEG 9
#define PIXFORMAT_PNG 8
#define IMAGE_HINT_CENTER 1
#define IMAGE_HINT_SCALE_ASPECT_KEEP 2
#define IMAGE_HINT_SCALE_ASPECT_EXPAND 4
#define IMAGE_HINT_SCALE_ASPECT_IGNORE 8
#define IMAGE_HINT_BLACK_BACKGROUND 16
#define IMAGE_HINT_TRANSPOSE 32
#define IMAGE_HINT_AREA 64
#define IMAGE_HINT_BICUBIC 128
#define IMAGE_HINT_BILINEAR 256
#define IMAGE_HINT_EXTRACT_RGB_CHANNEL_FIRST 512
#define IMAGE_HINT_APPLY_COLOR_PALETTE_FIRST 1024
#define PY_ASSERT_TRUE_MSG(c,m) do {if(!(c))nlr_raise(m);}while(0)
enum {MP_QSTR_x_scale,MP_QSTR_y_scale,MP_QSTR_roi,MP_QSTR_rgb_channel,MP_QSTR_alpha,MP_QSTR_color_palette,MP_QSTR_alpha_palette,MP_QSTR_hint,MP_QSTR_copy,MP_QSTR_quality,MP_QSTR_subsampling,MP_QSTR_out};
typedef int pixformat_t;
typedef mp_obj_t mp_rom_obj_t;
typedef union {mp_obj_t u_obj,u_rom_obj;intptr_t u_int;bool u_bool;} mp_arg_val_t;
typedef struct {int qstr,flags;mp_arg_val_t value;} mp_arg_t;
typedef struct {int x,y,w,h;} rectangle_t;
typedef struct {
    int w,h;
    union {unsigned pixfmt;struct {unsigned is_color:1;unsigned unused:2;unsigned is_compressed:1;unsigned is_bayer:1;unsigned is_yuv:1;};};
    uint32_t size;
    union {uint8_t *pixels,*data;};
    void *_raw;
} image_t;
typedef struct {image_t _cobj;mp_obj_t _backing;} py_image_obj_t;
typedef struct {void *buf;size_t len;bool writable;} mp_buffer_info_t;
static mp_obj_t destination;
static void mp_get_buffer_raise(mp_obj_t obj,mp_buffer_info_t *info,mp_uint_t flags) {
    *info=*(mp_buffer_info_t *)obj;
    if((flags & MP_BUFFER_WRITE) && !info->writable)nlr_raise("read-only buffer");
}
static void *native[64];static int depth,mode,umm_depth,umm_marks;static void *umm_data;static bool make_copy,scale;
static py_image_obj_t result;
static uint8_t copied[512];
static bool frame_live;
static int bytearray_mode;
enum {PNG_DISABLED=1,JPEG_FAIL,DRAW_FAIL,ALLOC_FAIL,OVERSIZE,FRAMEBUFFER_FAIL,SUCCESS,UMM_MARK_FAIL,CODEC_RAISE,OBJECT_FAIL};
static void umm_alloc_mark(void){
    if(mode==UMM_MARK_FAIL)nlr_raise("umm mark failure");
    assert(!umm_depth);umm_depth=1;umm_marks++;
}
static void umm_alloc_free_till_mark(void){assert(umm_depth);free(umm_data);umm_data=NULL;umm_depth=0;}

static void fb_alloc_mark(void){assert(depth<64);native[depth++]=NULL;}
static void *fb_alloc(uint32_t n,int hint){(void)hint;assert(depth<64);void *p=malloc(n);assert(p);native[depth++]=p;return p;}
static void fb_free(void){assert(depth);free(native[--depth]);}
static void fb_alloc_free_till_mark(void){while(depth){bool mark=!native[depth-1];fb_free();if(mark)return;}}
static image_t *py_image_cobj(mp_obj_t obj){return &((py_image_obj_t *)obj)->_cobj;}
static mp_obj_t mp_obj_new_bytearray_by_ref(size_t size,void *data){assert(size);bytearray_mode=1;return data;}
static mp_obj_t mp_obj_new_esp_vision_bytearray(size_t size,void *data){assert(size);bytearray_mode=2;return data;}
static void mp_arg_parse_all(size_t n,const mp_obj_t *p,mp_map_t *k,size_t count,const mp_arg_t *allowed,mp_arg_val_t *out){
    (void)n;(void)p;(void)k;
    for(size_t i=0;i<count;i++)out[i]=allowed[i].value;
    out[MP_QSTR_copy].u_bool=make_copy;
    out[MP_QSTR_out].u_obj=destination;
}
static rectangle_t py_helper_arg_to_roi(mp_obj_t o,image_t *i){(void)o;return (rectangle_t){0,0,i->w,i->h};}
static void py_helper_arg_to_scale(mp_obj_t x,mp_obj_t y,float *sx,float *sy){(void)x;(void)y;*sx=scale?2:1;*sy=1;}
static const void *py_helper_arg_to_palette(mp_obj_t o,int fmt){(void)fmt;return o?py_image_cobj(o)->data:NULL;}
static int fast_floorf(float x){return (int)x;}
static uint32_t image_size(const image_t *i){return i->is_compressed?i->size:i->w*i->h*2;}
static esp_vision_libs_transform_config_t py_libs_transform(uint32_t hint,float xs,float ys,int channel,int alpha,const uint16_t *palette,const uint8_t *ap) {
    (void)hint;
    return (esp_vision_libs_transform_config_t){.x_scale=xs,.y_scale=ys,.rgb_channel=channel,.alpha=alpha,
        .color_palette=palette,.color_palette_count=palette?256:0,.alpha_palette=ap,.alpha_palette_count=ap?256:0};
}
static uint32_t py_libs_raw_phase(const image_t *src,const rectangle_t *roi,const esp_vision_libs_transform_config_t *cfg) {(void)roi;(void)cfg;return src->pixfmt;}
static const image_t *py_libs_decode(const image_t *src,image_t *decoded) {(void)decoded;if(mode==DRAW_FAIL && src->is_compressed)nlr_raise("draw failure");return src;}
static void py_libs_render(image_t *dst,const image_t *src,const rectangle_t *roi,const esp_vision_libs_transform_config_t *cfg) {
    (void)src;(void)roi;(void)cfg;if(mode==DRAW_FAIL)nlr_raise("draw failure");memset(dst->data,0x5c,image_size(dst));
}
static mp_obj_t py_libs_jpeg_into(const image_t *src,int quality,int subsampling,mp_obj_t out) {
    assert(src->pixfmt==PIXFORMAT_RGB565 && quality==90 && out==destination);
    return out;
}
static uint8_t encoded[512];
static bool encoded_live;
static void free_encoded(void *raw,size_t size) {
    if (raw==copied) {
        assert(frame_live && size==128);
        frame_live=false;
        return;
    }
    assert(encoded_live && raw==encoded && size==sizeof(encoded));
    encoded_live=false;
}
#define m_del(type,ptr,count) free_encoded(ptr,sizeof(type)*(count))
static size_t py_libs_encode(const image_t *src,image_t *dst,const rectangle_t *roi,
    const esp_vision_libs_transform_config_t *transform,int quality,int subsampling) {
    (void)src;(void)roi;(void)quality;(void)subsampling;
    if(mode==DRAW_FAIL && transform)nlr_raise("draw failure");
    if(mode==CODEC_RAISE)nlr_raise("codec failure");
    if(mode==PNG_DISABLED)nlr_raise("PNG encoder is not enabled");
    if(mode==JPEG_FAIL)nlr_raise("Libs operation failed");
    assert(!encoded_live);
    encoded_live=true;
    dst->size=mode==OVERSIZE?300:16;
    dst->_raw=encoded;
    dst->data=encoded+16;
    memset(dst->data,0x69,dst->size);
    return sizeof(encoded);
}
static void image_alloc(image_t *i,size_t n){if(mode==ALLOC_FAIL)nlr_raise("image allocation failure");assert(n<=sizeof(copied));i->data=copied;}
static size_t image_alloc_conversion(image_t *i,size_t n){
    image_alloc(i,n);
    assert(!frame_live);
    frame_live=true;
    i->_raw=i->data;
    return n;
}
static void py_helper_update_framebuffer(image_t *i){(void)i;assert(!encoded_live);if(mode==FRAMEBUFFER_FAIL)nlr_raise("framebuffer update failure");}
static mp_obj_t py_image_from_struct(image_t *i){if(mode==OBJECT_FAIL)nlr_raise("image object failure");result=(py_image_obj_t){._cobj=*i};return &result;}
'''

CASES = r'''
static void run_output_case(int scenario) {
    uint8_t pixels[512];
    uint8_t output_pixels[128];
    memset(pixels,0x25,sizeof(pixels));
    memset(output_pixels,0xa5,sizeof(output_pixels));
    py_image_obj_t source={._cobj={.w=8,.h=8,.pixfmt=PIXFORMAT_RGB565,.data=pixels}};
    py_image_obj_t out={._cobj={.w=8,.h=8,.pixfmt=PIXFORMAT_GRAYSCALE,.data=output_pixels}};
    mp_buffer_info_t backing={.buf=output_pixels,.len=sizeof(output_pixels),.writable=scenario!=3};
    const char *expected=NULL;
    uint16_t colors[256]={0};
    py_image_obj_t palette_image={._cobj={.w=256,.h=1,.pixfmt=PIXFORMAT_RGB565,.data=(uint8_t *)colors}};
    mp_buffer_info_t palette_backing={.buf=colors,.len=sizeof(colors),.writable=true};
    mp_rom_obj_t palette=MP_ROM_NONE;
    switch(scenario){
        case 0: source._backing=out._backing=MP_OBJ_SENTINEL;break;
        case 1: out._cobj.data=pixels;expected="out must not overlap the source image";break;
        case 2: out._cobj.data=pixels+1;expected="out must not overlap the source image";break;
        case 3: out._backing=&backing;expected="read-only buffer";break;
        case 4: out._cobj.w=7;expected="out must match the result dimensions and format";break;
        case 5: out._backing=&backing;backing.buf=output_pixels+1;expected="Image backing buffer changed";break;
        case 12: case 13: case 14: case 15:
            source._cobj.pixfmt=PIXFORMAT_JPEG;
            source._cobj.size=159;
            if(scenario==13)out._cobj.pixfmt=PIXFORMAT_RGB565;
            if(scenario==14){
                scale=true;
                expected="out requires a supported nearest transform or an unscaled grayscale palette";
            }
            if(scenario==15){
                out._cobj.data=pixels+150;
                expected="out must not overlap the source image";
            }
            break;
        case 10: source._cobj.is_yuv=1;break;
        case 11: source._cobj.is_yuv=1;scale=true;
            expected="out requires a supported nearest transform or an unscaled grayscale palette";break;
        case 6: case 7: case 8: case 9:
            source._cobj.pixfmt=scenario==7?PIXFORMAT_BINARY:PIXFORMAT_GRAYSCALE;
            out._cobj.pixfmt=PIXFORMAT_RGB565;
            palette=&palette_image;
            if(scenario==8){
                scale=true;
                expected="out requires a supported nearest transform or an unscaled grayscale palette";
            }
            if(scenario==9){
                palette_image._backing=&palette_backing;
                palette_backing.buf=colors+1;
                expected="Image backing buffer changed";
            }
            break;
    }
    destination=&out;
    make_copy=true;
    mode=ALLOC_FAIL;
    mp_obj_t args[]={&source};
    nlr_buf_t nlr;
    if(!nlr_push(&nlr)){
        mp_obj_t answer=py_image_to(out._cobj.pixfmt,palette,false,1,args,NULL);
        nlr_pop();
        assert(!expected && answer==&out);
        assert(output_pixels[0]==0x5c && output_pixels[127]==0x5c);
    }else{
        assert(expected && !strcmp(nlr.ret_val,expected));
        assert(output_pixels[0]==0xa5 && output_pixels[127]==0xa5);
    }
    for(size_t i=0;i<sizeof(pixels);i++)assert(pixels[i]==0x25);
}
int main(int argc,char **argv){
    if(argc==2 && !strcmp(argv[1],"bytearray")){
        uint8_t pixels[128]={0};
        py_image_obj_t image={._cobj={.w=8,.h=8,.pixfmt=PIXFORMAT_RGB565,.data=pixels,._raw=pixels}};
        assert(py_image_bytearray(&image)==pixels && bytearray_mode==1);
        image._backing=MP_OBJ_SENTINEL;
        assert(py_image_bytearray(&image)==pixels && bytearray_mode==2);
        puts("PASS bytearray");
        return 0;
    }
    if(argc==2){run_output_case(atoi(argv[1]));puts("PASS output");return 0;}
    assert(argc==6);int source_format=atoi(argv[5]);mode=atoi(argv[1]);int target=atoi(argv[2]);make_copy=atoi(argv[3]);scale=atoi(argv[4]);
    uint8_t pixels[512];memset(pixels,0x25,sizeof(pixels));
    for(int repeat=0;repeat<32;repeat++){
        py_image_obj_t source={._cobj={.w=8,.h=8,.pixfmt=source_format,.size=64,.data=pixels}};
        mp_obj_t args[]={&source};
        nlr_buf_t nlr;
        if(!nlr_push(&nlr)){
            mp_obj_t answer=py_image_to(target,MP_ROM_NONE,false,1,args,NULL);
            assert(mode==SUCCESS && answer==&result);nlr_pop();
            if(target==PIXFORMAT_PNG || target==PIXFORMAT_JPEG) {
                assert(result._cobj.size==16 && result._cobj.data[0]==0x69);
                if(make_copy) {
                    assert(encoded_live && result._cobj.data==encoded+16 && result._cobj._raw==encoded);
                    free_encoded(result._cobj._raw,sizeof(encoded));
                } else {
                    assert(result._cobj.data==pixels && !result._cobj._raw);
                }
            } else {
                assert(result._cobj.data[0]==0x5c);
                if(frame_live){
                    assert(result._backing==MP_OBJ_SENTINEL);
                    free_encoded(result._cobj._raw,128);
                }
            }
        }else{
            assert(mode!=SUCCESS);
            const char *expected=mode==PNG_DISABLED?"PNG encoder is not enabled":mode==JPEG_FAIL?"Libs operation failed":mode==DRAW_FAIL?"draw failure":mode==ALLOC_FAIL?"image allocation failure":mode==OVERSIZE?"The image doesn't fit in the frame buffer!":mode==UMM_MARK_FAIL?"umm mark failure":mode==CODEC_RAISE?"codec failure":mode==OBJECT_FAIL?"image object failure":"framebuffer update failure";
            assert(!strcmp(nlr.ret_val,expected));
            // Failure before final publication must not replace source metadata.
            assert(source._cobj.pixfmt==(unsigned)source_format && source._cobj.data==pixels);
            if(mode==OVERSIZE)for(size_t i=0;i<sizeof(pixels);i++)assert(pixels[i]==0x25);
        }
        assert(!encoded_live);
        assert(!frame_live);
        assert(!callbacks && depth==0 && !umm_depth && !umm_data);
        assert(!umm_marks);
    }
    puts("PASS conversion");return 0;
}
'''


class ImageConversionLifetimeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which('cc')
        if not compiler:
            raise unittest.SkipTest('native C compiler unavailable')
        cls.directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        path = Path(cls.directory.name)
        source = (ROOT / 'modules/py_image.c').read_text()
        bindings = (
            'static mp_obj_t py_image_bytearray(',
            'static bool py_image_is_packed_color(',
            'static bool py_image_is_direct_bayer_rgb565(',
            'static void py_image_check_backing(',
            'static mp_obj_t py_image_render_into(',
            'static mp_obj_t py_image_render_conversion_copy(',
            'static mp_obj_t py_image_to(',
        )
        (path / 'test.c').write_text(RUNTIME + SHIMS
                                     + ''.join(function(source, name) for name in bindings) + CASES)
        cls.executable = path / 'test'
        flags = os.environ.get('IMAGE_LIFETIME_CFLAGS', '').split()
        result = subprocess.run([compiler, '-std=gnu11', '-O0', '-g', '-Wall', '-Wextra',
                                 '-Wno-unused-function', '-Wno-unused-variable', '-Wno-unused-parameter',
                                 '-DCONFIG_ESP_VISION_LIBS_IMAGE=1', '-I', str(ROOT / 'components/esp_vision_libs/include'),
                                 *flags, str(path / 'test.c'), '-o', str(cls.executable)], capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise RuntimeError(result.stderr)

    def run_case(self, mode, target=8, copy=False, scale=False, source=1):
        result = subprocess.run([str(self.executable), str(mode), str(target), str(int(copy)), str(int(scale)), str(source)],
                                capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('PASS conversion', result.stdout)

    def test_codec_exception_preserves_source_metadata(self):
        self.run_case(9)

    def test_decode_exception_preserves_source_metadata(self):
        self.run_case(3, target=0, source=8, copy=True)

    def test_png_disabled_does_not_publish_output(self):
        self.run_case(1)

    def test_jpeg_encoder_failure_does_not_publish_output(self):
        self.run_case(2, target=9)

    def test_compressed_resize_draw_failure(self):
        self.run_case(3, scale=True)

    def test_uncompressed_conversion_draw_failure(self):
        self.run_case(3, target=0)

    def test_copy_allocation_failure_preserves_source(self):
        self.run_case(4, target=0, copy=True)

    def test_aligned_frame_released_on_render_or_object_failure(self):
        self.run_case(3, target=0, copy=True)
        self.run_case(10, target=0, copy=True)

    def test_bytearray_provenance_does_not_depend_on_alignment(self):
        result = subprocess.run([str(self.executable), 'bytearray'], capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('PASS bytearray', result.stdout)

    def test_in_place_capacity_failure_after_compression(self):
        self.run_case(5)

    def test_framebuffer_publication_failure(self):
        self.run_case(6)

    def test_successful_compressed_and_raw_copy_and_in_place(self):
        for target in (0, 8, 9):
            for copy in (False, True):
                with self.subTest(target=target, copy=copy):
                    self.run_case(7, target=target, copy=copy)

    def test_reused_output_never_allocates_or_aliases(self):
        for scenario in range(16):
            with self.subTest(scenario=scenario):
                result = subprocess.run([str(self.executable), str(scenario)], capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn('PASS output', result.stdout)


if __name__ == '__main__':
    unittest.main()
