# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Run production JPEG allocation/fallback paths through the public Libs codec and real encoder."""
import ctypes
import io
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from test_jpeg_validation import function, header_segments

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = Path(__file__).with_name('jpeg_cpu_stubs')

HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "imlib.h"
#include "jpeg_validate.h"
#include "esp_vision_libs/image/codec.h"
typedef int esp_err_t;
#define ESP_VISION_JPEG_REUSE_DMA_LIMIT (1024U * 1024U)
#define ESP_VISION_JPEG_CPU_MAX_OUTPUT (1024UL * 1024UL)
#define ESP_OK 0
#define ESP_ERR_INVALID_ARG 1
#define ESP_ERR_INVALID_SIZE 2
#define ESP_ERR_INVALID_RESPONSE 3
#define ESP_ERR_NOT_SUPPORTED 4
#define ESP_ERR_INVALID_STATE 5
#define ESP_ERR_NO_MEM 6
#define ESP_ERR_TIMEOUT 7
#define MALLOC_CAP_8BIT 1
#define ESP_CACHE_MSYNC_FLAG_INVALIDATE 1
#define ESP_CACHE_MSYNC_FLAG_DIR_C2M 4
#define JPEG_ENC_ALLOC_INPUT_BUFFER 0
#define JPEG_ENC_ALLOC_OUTPUT_BUFFER 1
#define ESP_VISION_HAS_NEW_JPEG_ENCODER 0
#define JPEG_ENCODE_IN_FORMAT_RGB565 2
#define JPEG_ENCODE_IN_FORMAT_GRAY 1
#define JPEG_DOWN_SAMPLING_YUV422 2
#define JPEG_DOWN_SAMPLING_GRAY 1
#define JPEG_DOWN_SAMPLING_YUV444 3
#define JPEG_DOWN_SAMPLING_YUV420 4
#define ESP_VISION_JPEG_DMA_MAX_DIMENSION ((1U << 14) - 1)
#define ESP_VISION_JPEG_DMA_MAX_OUTPUT ((1U << 28) - 1)
typedef int jpeg_enc_input_format_t,jpeg_down_sampling_type_t;
typedef struct {int buffer_direction;} jpeg_encode_memory_alloc_cfg_t;
typedef struct {uint32_t width,height;int src_type,sub_sample,image_quality;} jpeg_encode_cfg_t;
static struct {void *encoder;uint8_t *input_buf,*jpeg_buf,*cpu_buf,*reuse_dma;size_t input_buf_size,jpeg_buf_size,cpu_buf_size,reuse_dma_size;} s_jpeg;
static esp_vision_libs_bytes_buffer_t s_reuse_cpu;
static size_t idf_calls,scratch_calls,cpu_calls,hardware_calls,live_bytes,peak_bytes,shrink_calls,engine_calls;
static int engine_result;
static size_t cache_calls;
static int cache_result,output_dirty,inject_eviction;
static bool s_jpeg_hw_unavailable;
static size_t native_largest=2u<<20,scratch_capacity;
static size_t requested[64];
static uint64_t fail_mask;
static int scratch_fail,cpu_fault,hardware_result,vm_task=1,shrink_mode,single_block;
static uintptr_t old_scratch,new_cache;
// Decoder contexts are outside this encoder-only harness and are never created.
static void test_log(const char *tag,const char *fmt,...) {(void)tag;(void)fmt;}
#define ESP_LOGW(...) test_log(__VA_ARGS__)
#define ESP_LOGD(...) test_log(__VA_ARGS__)
static size_t heap_caps_get_largest_free_block(uint32_t caps) {assert(caps==MALLOC_CAP_8BIT);return native_largest;}
static size_t heap_caps_get_free_size(uint32_t caps) {assert(caps==MALLOC_CAP_8BIT);return 2u<<20;}
static const uint8_t *source_pixels;
static uint8_t *result_pixels;
static size_t result_size;
static bool direct;
static const uint8_t *dma_start, *dma_end;
static uint8_t *direct_output;
static size_t direct_capacity;
static size_t growing_fallback_calls, reserve_calls;
static int fallback_quality, fallback_sampling;
typedef struct {void *raw;int mode;} test_reservation_t;
static bool esp_ptr_dma_ext_capable(const void *address) {
    return dma_start && (uintptr_t)address >= (uintptr_t)dma_start &&
           (uintptr_t)address < (uintptr_t)dma_end;
}
typedef struct {void *raw;uint8_t *data;size_t size;} allocation_t;
static allocation_t allocations[32];
static void checked_guards(const allocation_t *allocation) {
    for(size_t k=0;k<16;k++) {
        assert(allocation->data[-16+(int)k]==0xa7);
        assert(allocation->data[allocation->size+k]==0xb9);
    }
}
static void *tracked_alloc(size_t size) {
    assert(!single_block || live_bytes==0);
    for(size_t i=0;i<32;i++) if(!allocations[i].raw) {
        uint8_t *raw=malloc(size+192);assert(raw);
        uint8_t *data=(uint8_t *)(((uintptr_t)raw+127)&~(uintptr_t)63);
        memset(data-16,0xa7,16);memset(data+size,0xb9,16);
        allocations[i]=(allocation_t){raw,data,size};live_bytes+=size;
        if(live_bytes>peak_bytes)peak_bytes=live_bytes;
        return data;
    }
    abort();
}
void tracked_free(void *data) {
    if(!data)return;
    for(size_t i=0;i<32;i++) if(allocations[i].data==data) {
        checked_guards(&allocations[i]);
        live_bytes-=allocations[i].size;free(allocations[i].raw);
        allocations[i]=(allocation_t){0};return;
    }
    abort();
}
static void *jpeg_alloc_encoder_mem(size_t size,const jpeg_encode_memory_alloc_cfg_t *cfg,size_t *actual) {
    assert(direct || (!s_jpeg.cpu_buf && !s_jpeg.cpu_buf_size));
    assert(cfg->buffer_direction==0 || cfg->buffer_direction==1);
    assert(!direct || cfg->buffer_direction==JPEG_ENC_ALLOC_OUTPUT_BUFFER);
    idf_calls++;assert(idf_calls<64);requested[idf_calls]=size;
    *actual=(size+63)&~(size_t)63;
    if(fail_mask & ((uint64_t)1<<idf_calls))return NULL;
    uint8_t *result=tracked_alloc(*actual);
    if(cfg->buffer_direction==JPEG_ENC_ALLOC_OUTPUT_BUFFER) {
        // The actual IDF allocator is aligned_calloc: output cache lines start
        // dirty even though DMA will replace their backing memory.
        memset(result,0,*actual);output_dirty=1;
    }
    if(direct) {direct_output=result;direct_capacity=*actual;}
    return result;
}
static esp_vision_libs_status_t reserve_jpeg(void *user,size_t size,void **data,size_t *capacity) {
    assert(direct_output && live_bytes>=direct_capacity);
    test_reservation_t *buffer=user;
    reserve_calls++;
    if(buffer->mode>0)return (esp_vision_libs_status_t)buffer->mode;
    if(buffer->mode==-3 || buffer->mode==-4) {
        *data=buffer->mode==-3 ? (void *)source_pixels : direct_output;
        *capacity=size;
        return ESP_VISION_LIBS_OK;
    }
    buffer->raw=tracked_alloc(size);
    *data=buffer->raw;
    *capacity=buffer->mode==-2 ? size-1 : size;
    return ESP_VISION_LIBS_OK;
}
esp_vision_libs_status_t evl_imlib_jpeg_encode_growing(const esp_vision_libs_image_view_t *source,
    const esp_vision_libs_rect_t *roi,const esp_vision_libs_transform_config_t *transform,
    const esp_vision_libs_encode_config_t *config,esp_vision_libs_jpeg_reserve_fn reserve,void *user,
    esp_vision_libs_bytes_buffer_t *out) {
    (void)roi;(void)transform;(void)reserve;(void)user;(void)out;
    assert(source->data==source_pixels);
    fallback_quality=config->quality;
    fallback_sampling=config->subsampling;
    growing_fallback_calls++;
    return ESP_VISION_LIBS_BUSY;
}
static void *esp_vision_memory_malloc(size_t size,uint32_t caps) {
    assert(size>=1024 && size<=ESP_VISION_JPEG_CPU_MAX_OUTPUT && size<=native_largest-64 && caps==MALLOC_CAP_8BIT);
    assert(!s_jpeg.input_buf && !s_jpeg.jpeg_buf && !s_jpeg.cpu_buf);
    assert(!s_jpeg.input_buf_size && !s_jpeg.jpeg_buf_size && !s_jpeg.cpu_buf_size);
    scratch_capacity=size;scratch_calls++;return scratch_fail ? NULL : tracked_alloc(size);
}
static void *esp_vision_memory_realloc(void *data,size_t size,uint32_t caps) {
    assert(data && size && size<=scratch_capacity && caps==MALLOC_CAP_8BIT);
    assert(!s_jpeg.cpu_buf && !s_jpeg.cpu_buf_size);
    old_scratch=(uintptr_t)data;shrink_calls++;
    if(shrink_mode==2)return NULL;
    for(size_t i=0;i<32;i++) if(allocations[i].data==data) {
        checked_guards(&allocations[i]);assert(size<=allocations[i].size);
        if(shrink_mode==1) {
            // Model a generic heap move to non-DMA-aligned CPU memory.
            assert(!single_block);
            size_t old_size=allocations[i].size;
            uint8_t *moved=tracked_alloc(size+1);
            memcpy(moved+1,data,size);
            tracked_free(data);
            for(size_t j=0;j<32;j++) if(allocations[j].data==moved) {
                memset(moved-15,0xa7,16);
                allocations[j].data=moved+1;allocations[j].size=size;
                live_bytes--;new_cache=(uintptr_t)(moved+1);
                assert(old_size>=size);return moved+1;
            }
            abort();
        }
        live_bytes-=allocations[i].size-size;allocations[i].size=size;
        memset(allocations[i].data+size,0xb9,16);
        new_cache=(uintptr_t)data;return data;
    }
    abort();
}
static int esp_cache_msync(void *address,size_t size,int flags) {
    assert(address==(direct ? direct_output : s_jpeg.jpeg_buf));
    assert(size==(direct ? direct_capacity : s_jpeg.jpeg_buf_size));
    assert(((uintptr_t)address%64)==0 && size%64==0);
    assert(flags==(ESP_CACHE_MSYNC_FLAG_DIR_C2M|ESP_CACHE_MSYNC_FLAG_INVALIDATE));
    assert(direct || (!s_jpeg.cpu_buf && !s_jpeg.cpu_buf_size));
    cache_calls++;
    if(cache_result!=ESP_OK)return cache_result;
    output_dirty=0;return ESP_OK;
}
static bool esp_vision_camera_is_vm_task(void) {return vm_task;}
static int esp_vision_jpeg_ensure_encoder(void) {engine_calls++;s_jpeg.encoder=(void *)(uintptr_t)1;return engine_result;}
static int jpeg_del_encoder_engine(void *engine) {assert(engine);return ESP_OK;}
extern bool imlib_jpeg_compress(image_t *,image_t *,int,bool,jpeg_subsampling_t);
static int jpeg_encoder_process(void *engine,const jpeg_encode_cfg_t *cfg,const uint8_t *input,
                                uint32_t input_size,uint8_t *output,uint32_t capacity,uint32_t *length) {
    assert(engine && cfg && input==(direct ? source_pixels : s_jpeg.input_buf));
    assert(output==(direct ? direct_output : s_jpeg.jpeg_buf));
    assert(capacity+1024==(direct ? direct_capacity : s_jpeg.jpeg_buf_size));
    assert(memcmp(input,source_pixels,input_size)==0);
    assert(direct || (!s_jpeg.cpu_buf && !s_jpeg.cpu_buf_size));
    assert(((uintptr_t)input%(direct ? 16 : 64))==0 && ((uintptr_t)output%64)==0);
    if(!direct) {
        assert(cfg->sub_sample==(cfg->src_type==JPEG_ENCODE_IN_FORMAT_RGB565 ?
                                 JPEG_DOWN_SAMPLING_YUV422 : JPEG_DOWN_SAMPLING_GRAY));
    }
    hardware_calls++;*length=0;
    if(hardware_result==ESP_OK) {
        image_t src={.w=(int)cfg->width,.h=(int)cfg->height,
                     .pixfmt=cfg->src_type==JPEG_ENCODE_IN_FORMAT_RGB565 ? PIXFORMAT_RGB565 : PIXFORMAT_GRAYSCALE,
                     .pixels=(uint8_t *)input};
        image_t dst={.w=src.w,.h=src.h,.pixfmt=PIXFORMAT_JPEG,.size=capacity,.pixels=output};
        jpeg_subsampling_t sampling=JPEG_SUBSAMPLING_AUTO;
        if(direct) {
            switch(cfg->sub_sample) {
                case JPEG_DOWN_SAMPLING_GRAY: assert(!src.is_color); break;
                case JPEG_DOWN_SAMPLING_YUV444: sampling=JPEG_SUBSAMPLING_444; break;
                case JPEG_DOWN_SAMPLING_YUV422: sampling=JPEG_SUBSAMPLING_422; break;
                case JPEG_DOWN_SAMPLING_YUV420: sampling=JPEG_SUBSAMPLING_420; break;
                default: abort();
            }
        }
        assert(!imlib_jpeg_compress(&src,&dst,cfg->image_quality,false,sampling));
        *length=dst.size;
        if(inject_eviction && output_dirty) {
            // Model dirty calloc cache lines evicting after the payload DMA
            // write and before the driver's M2C. CPU header lines are separate.
            size_t entropy=0;
            for(size_t i=2;i+4<dst.size;i++) if(output[i]==0xff && output[i+1]==0xda) {
                entropy=i+2+((size_t)output[i+2]<<8)+output[i+3];break;
            }
            size_t start=(entropy+191)&~(size_t)63;
            assert(entropy && start+128<dst.size-2);
            memset(output+start,0,128);
        }
    }
    return hardware_result;
}
static esp_vision_libs_status_t intercepted_libs_encode(const esp_vision_libs_image_view_t *src,
    int quality,esp_vision_libs_subsampling_t sampling,esp_vision_libs_bytes_buffer_t *dst) {
    assert(dst->data && dst->capacity_bytes==scratch_capacity && sampling==ESP_VISION_LIBS_JPEG_422);
    cpu_calls++;
    if(cpu_fault==1)return ESP_VISION_LIBS_BUFFER_TOO_SMALL;
    esp_vision_libs_status_t status=esp_vision_libs_jpeg_encode_into(src,quality,sampling,dst);
    if(cpu_fault==2 && dst->size_bytes)dst->data[dst->size_bytes-1]=0;
    if(cpu_fault==3)dst->size_bytes=0;
    if(cpu_fault==4)dst->size_bytes=scratch_capacity+1;
    if(cpu_fault==5)dst->data++;
    return status;
}
#define free tracked_free
#define esp_vision_libs_jpeg_encode_into intercepted_libs_encode
'''

GROWING_HARNESS = r'''
#include "codec_backend.h"
#include "validation_image.h"
#include <limits.h>
#include <stdlib.h>
#define ESP_PLATFORM 1
void tracked_free(void *data);
#define free tracked_free
static void *allocate_pixels(size_t count) {(void)count;abort();}
void evl_port_free(void *data) {(void)data;abort();}
esp_vision_libs_status_t esp_vision_libs_image_transform(esp_vision_libs_context_t context,
    const esp_vision_libs_image_view_t *source,const esp_vision_libs_rect_t *roi,
    const esp_vision_libs_transform_config_t *config,esp_vision_libs_image_buffer_t *out) {
    (void)context;(void)source;(void)roi;(void)config;(void)out;abort();
}
'''

WRAPPERS = r'''
void fallback_reset(void) {
    esp_vision_jpeg_encode_deinit();assert(live_bytes==0);
    idf_calls=scratch_calls=cpu_calls=hardware_calls=peak_bytes=shrink_calls=engine_calls=0;engine_result=ESP_OK;
    memset(requested,0,sizeof(requested));fail_mask=0;scratch_fail=cpu_fault=0;vm_task=1;
    hardware_result=ESP_ERR_TIMEOUT;result_pixels=NULL;result_size=0;
    native_largest=2u<<20;scratch_capacity=0;
    shrink_mode=single_block=0;old_scratch=new_cache=0;
    cache_calls=0;cache_result=ESP_OK;output_dirty=inject_eviction=0;
    direct=false;dma_start=dma_end=NULL;direct_output=NULL;direct_capacity=0;
    growing_fallback_calls=reserve_calls=0;
    fallback_quality=fallback_sampling=0;
}
void fallback_engine(int result) {engine_result=result;}
void fallback_cache(int result,int evict) {cache_result=result;inject_eviction=evict;}
void fallback_dirty(void) {assert(s_jpeg.jpeg_buf);output_dirty=1;}
void fallback_shrink(int mode,int only_one_block) {shrink_mode=mode;single_block=only_one_block;}
void fallback_largest(size_t value) {native_largest=value;}
void fallback_config(uint64_t failures,int scratch,int fault,int hardware,int vm) {
    fail_mask=failures;scratch_fail=scratch;cpu_fault=fault;hardware_result=hardware;vm_task=vm;
}
int fallback_encode(uint8_t *pixels,int width,int height,int color,int quality) {
    source_pixels=pixels;
    size_t stride=(size_t)width*(color ? 2 : 1);
    esp_vision_libs_image_view_t image={.width=width,.height=height,.stride_bytes=stride,
        .format=color ? ESP_VISION_LIBS_RGB565_LE : ESP_VISION_LIBS_GRAY8,.size_bytes=stride*height,.data=pixels};
    result_pixels=(uint8_t *)(uintptr_t)1;result_size=123;
    return esp_vision_jpeg_encode(&image,quality,&result_pixels,&result_size);
}
int direct_encode(uint8_t *pixels,uint32_t width,uint32_t height,int color,int quality,int sampling,
                  size_t size,size_t padding,size_t dma_size,int reserve_mode,int reuse) {
    source_pixels=pixels;
    size_t stride=(size_t)width*(color ? 2 : 1);
    esp_vision_libs_image_view_t image={.width=width,.height=height,.stride_bytes=stride+padding,
        .format=color ? ESP_VISION_LIBS_RGB565_LE : ESP_VISION_LIBS_GRAY8,.size_bytes=size,.data=pixels};
    result_pixels=(uint8_t *)(uintptr_t)1;result_size=123;
    direct=true;dma_start=pixels;dma_end=pixels+dma_size;
    int result;
    if(reserve_mode != -1) {
        test_reservation_t buffer={.mode=reserve_mode};
        uint8_t untouched=0x42;
        esp_vision_libs_bytes_buffer_t output={&untouched,1,1,1};
        esp_vision_libs_encode_config_t config={.quality=quality,.subsampling=sampling};
        result=esp_vision_libs_jpeg_encode_growing(&image,NULL,NULL,&config,reserve_jpeg,&buffer,&output);
        if(result==ESP_VISION_LIBS_OK) {
            assert(buffer.raw==output.data && output.data!=direct_output);
            assert(output.size_bytes==output.required_bytes && output.size_bytes==output.capacity_bytes);
            result_pixels=output.data;result_size=output.size_bytes;
        } else {
            assert(output.data==&untouched && untouched==0x42 && output.capacity_bytes==1 &&
                   output.size_bytes==1 && output.required_bytes==1);
            free(buffer.raw);
            result_pixels=NULL;result_size=0;
        }
    } else {
        result=esp_vision_jpeg_encode_direct(&image,quality,sampling,&result_pixels,&result_size,reuse);
        if(result_pixels)assert(result_pixels==direct_output);
    }
    direct=false;
    return result;
}
void direct_free(void) {
    if(result_pixels!=s_jpeg.reuse_dma)free(result_pixels);
    result_pixels=NULL;
    result_size=0;
}
void *fallback_output(void) {return result_pixels;}
size_t fallback_value(int field) {
    switch(field) {
      case 0:return result_size;case 1:return idf_calls;case 2:return scratch_calls;
      case 3:return cpu_calls;case 4:return hardware_calls;case 5:return live_bytes;
      case 6:return peak_bytes;case 7:return s_jpeg.input_buf_size;case 8:return s_jpeg.jpeg_buf_size;
      case 9:return scratch_capacity;
      case 10:return s_jpeg.cpu_buf_size;case 11:return shrink_calls;
      case 12:return old_scratch;case 13:return new_cache;case 14:return engine_calls;
      case 15:return cache_calls;
      case 16:return growing_fallback_calls;
      case 17:return reserve_calls;
      case 18:return fallback_quality;
      case 19:return fallback_sampling;
      default:abort();
    }
}
size_t fallback_requested(int call) {assert(call>0 && call<64);return requested[call];}
'''


class JpegCpuFallbackTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which('cc')
        if not compiler:
            raise unittest.SkipTest('native C compiler unavailable')
        cls.directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        cls.path = Path(cls.directory.name)
        source = (ROOT / 'platform/jpeg.c').read_text()
        production = '\n'.join(function(source, signature) for signature in (
            'static void esp_vision_jpeg_free_cpu_buffer(',
            'static void esp_vision_jpeg_free_buffers(',
            'void esp_vision_jpeg_encode_deinit(',
            'static size_t esp_vision_jpeg_capacity(',
            'static esp_err_t esp_vision_jpeg_ensure_buffers(',
            'static esp_err_t esp_vision_jpeg_image_format(',
            'static esp_err_t esp_vision_jpeg_process(',
            'static esp_err_t esp_vision_jpeg_encode_cpu(',
            'esp_err_t esp_vision_jpeg_encode(',
            'static bool esp_vision_jpeg_direct_sampling(',
            'static esp_err_t esp_vision_jpeg_encode_direct(',
            'bool evl_port_jpeg_encode_direct('))
        harness = cls.path / 'fallback.c'
        harness.write_text(HARNESS + production + WRAPPERS)
        # The real codec retains its original file/header; host shims only make
        # RGB565/GRAY and forbidden MicroPython allocation entry points linkable.
        codec = cls.path / 'jpege.c'
        native = ROOT / 'components/esp_vision_libs'
        image_codec = (native / 'src/image/image_codec.c').read_text()
        growing = cls.path / 'libs_growing.c'
        hook = image_codec.index('extern bool evl_port_jpeg_encode_direct(')
        growing.write_text(GROWING_HARNESS + image_codec[hook:image_codec.index(';', hook) + 1] +
                           '\n' + '\n'.join(function(image_codec, signature) for signature in (
                               'bool evl_jpeg_reserve_output_valid(',
                               'static esp_vision_libs_status_t evl_jpeg_copy_encoded(',
                               'static esp_vision_libs_status_t evl_jpeg_encode_growing(',
                               'esp_vision_libs_status_t esp_vision_libs_jpeg_encode_growing(')))
        codec_source = (native / 'src/backends/imlib/third_party/upstream/jpege.c').read_text()
        end = '#endif // (OMV_JPEG_CODEC_ENABLE == 0)'
        codec.write_text(codec_source[:codec_source.index(end) + len(end)] + '\n')
        # Use the production direct Libs call chain, including admission and
        # the backend guard; omit unrelated codecs and their device dependencies.
        direct = cls.path / 'libs_direct.c'
        pieces = [r'#include "imlib.h"', r'#include "esp_vision_libs/image/codec.h"',
                  r'#include "validation_image.h"', r'#include <stdatomic.h>',
                  'static atomic_flag imlib_busy = ATOMIC_FLAG_INIT;']
        for relative, signatures in (
            ('src/image/image_layout.c', ('size_t evl_image_row_bytes(',)),
            ('src/backends/imlib/port/image_bridge.c', ('pixformat_t evl_image_pixformat(',)),
            ('src/backends/imlib/port/imlib_scope.c', ('bool evl_imlib_try_lock(', 'void evl_imlib_unlock(')),
            ('src/backends/imlib/codec/image_codec.c', ('static jpeg_subsampling_t jpeg_subsampling(',
                                                     'esp_vision_libs_status_t evl_imlib_jpeg_encode_into(')),
            ('src/image/image_codec.c', ('static bool evl_api_jpeg_encode_into(',
                                        'static esp_vision_libs_status_t jpeg_prepare_output(',
                                        'esp_vision_libs_status_t esp_vision_libs_jpeg_encode_into(')),
        ):
            text = (native / relative).read_text()
            pieces.extend(function(text, signature) for signature in signatures)
        direct.write_text('\n'.join(pieces) + '\n')
        command = [compiler, '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-Wno-sign-compare',
                   '-shared', '-fPIC', '-DCONFIG_ESP_VISION_LIBS_CODEC=1', '-DCONFIG_ESP_VISION_LIBS_IMAGE=1',
                   '-I', str(FIXTURES), '-I', str(ROOT / 'platform'),
                   '-I', str(native / 'include'), '-I', str(native / 'src/image'), '-I', str(native / 'src'),
                   '-I', str(native / 'src/port')]
        result = subprocess.run([*command, '-Djpeg_compress=imlib_jpeg_compress', '-c',
                                 str(codec), '-o', str(cls.path / 'codec.o')], capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError(result.stderr)
        result = subprocess.run([*command, '-Djpeg_compress=imlib_jpeg_compress', '-c',
                                 str(direct), '-o', str(cls.path / 'libs_direct.o')], capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError(result.stderr)
        result = subprocess.run([*command, str(harness), str(growing), str(cls.path / 'codec.o'),
                                 str(cls.path / 'libs_direct.o'), str(native / 'src/image/jpeg_validate.c'),
                                 str(ROOT / 'platform/jpeg_validate.c'), '-lm',
                                 '-o', str(cls.path / 'fallback.so')], capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError(result.stderr)
        cls.counter = 0

    def setUp(self):
        type(self).counter += 1
        fresh = self.path / f'fresh-{self.counter}.so'
        shutil.copy2(self.path / 'fallback.so', fresh)
        self.lib = ctypes.CDLL(str(fresh))
        self.lib.fallback_config.argtypes = [ctypes.c_uint64, *([ctypes.c_int] * 4)]
        self.lib.fallback_encode.argtypes = [ctypes.c_void_p, *([ctypes.c_int] * 4)]
        self.lib.direct_encode.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32,
                                           *([ctypes.c_int] * 3), *([ctypes.c_size_t] * 3), ctypes.c_int, ctypes.c_int]
        self.lib.fallback_output.restype = ctypes.c_void_p
        self.lib.fallback_value.argtypes = [ctypes.c_int]
        self.lib.fallback_value.restype = ctypes.c_size_t
        self.lib.fallback_requested.argtypes = [ctypes.c_int]
        self.lib.fallback_requested.restype = ctypes.c_size_t
        self.lib.fallback_largest.argtypes = [ctypes.c_size_t]
        self.lib.fallback_engine.argtypes = [ctypes.c_int]
        self.lib.fallback_cache.argtypes = [ctypes.c_int, ctypes.c_int]
        self.lib.fallback_shrink.argtypes = [ctypes.c_int, ctypes.c_int]
        self.lib.fallback_reset()
        self.addCleanup(self.lib.fallback_reset)

    def encode(self, width=800, height=480, color=True, quality=60, data=None):
        raw = data if data is not None else bytes([0x35, 0x8a] if color else [71]) * (width * height)
        buffer = ctypes.create_string_buffer(raw)
        result = self.lib.fallback_encode(buffer, width, height, color, quality)
        self.assertEqual(buffer.raw[:-1], raw, 'CPU encoding must preserve every source byte')
        pointer = self.lib.fallback_output()
        length = self.lib.fallback_value(0)
        return result, ctypes.string_at(pointer, length) if pointer and length else b''

    def assert_empty(self):
        self.assertFalse(self.lib.fallback_output())
        self.assertEqual(self.lib.fallback_value(0), 0)

    def encode_direct(self, width=320, height=240, color=True, quality=60, sampling=3,
                      pointer_offset=0, row_padding=0, size_delta=0, dma_delta=0, reserve_mode=-1, reuse=False):
        raw = bytes([0x35, 0x8a] if color else [71]) * (width * height)
        buffer = ctypes.create_string_buffer(len(raw) + 32)
        address = ((ctypes.addressof(buffer) + 15) & ~15) + pointer_offset
        ctypes.memmove(address, raw, len(raw))
        status = self.lib.direct_encode(address, width, height, color, quality, sampling,
                                        len(raw) + size_delta, row_padding, len(raw) + dma_delta,
                                        reserve_mode, reuse)
        self.assertEqual(ctypes.string_at(address, len(raw)), raw)
        length = self.lib.fallback_value(0)
        output = self.lib.fallback_output()
        self.assertEqual(bool(output), bool(length))
        jpeg = ctypes.string_at(output, length) if output else b''
        live_after_encode = self.lib.fallback_value(5)
        self.lib.direct_free()
        return status, jpeg, live_after_encode

    def check_decoded(self, jpeg, size, color, *, sampling=None):
        try:
            from PIL import Image, JpegImagePlugin
        except ImportError:
            self.skipTest('Pillow required for independent full JPEG decoding')
        with Image.open(io.BytesIO(jpeg)) as decoded:
            decoded.load()
            self.assertEqual(decoded.size, size)
            self.assertEqual(decoded.mode, 'RGB' if color else 'L')
            if sampling is not None:
                self.assertEqual(JpegImagePlugin.get_sampling(decoded), sampling)

    def test_reusable_dma_growth_and_failed_handoff_do_not_poison_the_cache(self):
        self.lib.fallback_config(0, 0, 0, 0, 1)
        for width, height, allocations in ((64, 48, 1), (64, 48, 1), (320, 240, 2), (64, 48, 2)):
            status, jpeg, live = self.encode_direct(width, height, reuse=True)
            self.assertEqual(status, 0)
            self.check_decoded(jpeg, (width, height), True)
            self.assertEqual(self.lib.fallback_value(1), allocations)
            self.assertEqual(live, self.lib.fallback_value(5))
        self.assertEqual(self.lib.fallback_value(15), 4)
        self.lib.fallback_cache(7, 0)
        self.assertEqual(self.encode_direct(reuse=True), (7, b'', 0))
        self.assertEqual(self.lib.fallback_value(4), 4)
        self.lib.fallback_cache(0, 0)
        self.lib.fallback_config(1 << 3, 0, 0, 0, 1)
        self.assertEqual(self.encode_direct(reuse=True), (6, b'', 0))
        self.assertEqual(self.encode_direct(reuse=True)[0], 0)
        self.assertEqual(self.lib.fallback_value(1), 4)
        self.assertGreater(self.lib.fallback_value(5), 0)
        self.lib.fallback_reset()
        self.assertEqual(self.lib.fallback_value(5), 0)

    def test_growing_direct_hardware_preserves_sampling_and_owns_only_the_result(self):
        cases = (
            (True, 35, 0, 0x22), (True, 36, 0, 0x21), (True, 59, 0, 0x21),
            (True, 60, 2, 0x21), (True, 90, 2, 0x21), (True, 100, 3, 0x22),
            (False, 90, 0, 0x11), (False, 90, 1, 0x11), (False, 90, 3, 0x11),
        )
        for color, quality, sampling, expected in cases:
            with self.subTest(color=color, quality=quality, sampling=sampling):
                self.lib.fallback_reset()
                self.lib.fallback_config(0, 0, 0, 0, 1)
                status, jpeg, live = self.encode_direct(color=color, quality=quality, sampling=sampling,
                                                       reserve_mode=0)
                self.assertEqual(status, 0)
                self.check_decoded(jpeg, (320, 240), color)
                frame = next(jpeg[payload:end] for marker, _, payload, end in header_segments(jpeg) if marker == 0xc0)
                self.assertEqual(frame[5], 3 if color else 1)
                self.assertEqual(frame[7], expected)
                expected_scratch = 234496 if color else 119296
                self.assertEqual(self.lib.fallback_requested(1), expected_scratch)
                self.assertEqual(self.lib.fallback_value(1), 1)
                self.assertEqual(self.lib.fallback_value(4), 1)
                self.assertEqual(self.lib.fallback_value(6), expected_scratch + len(jpeg))
                self.assertEqual(self.lib.fallback_value(7), 0)
                self.assertEqual(self.lib.fallback_value(8), 0)
                self.assertEqual(self.lib.fallback_value(16), 0)
                self.assertEqual(self.lib.fallback_value(17), 1)
                self.assertEqual(live, len(jpeg))
                self.assertEqual(self.lib.fallback_value(5), 0)

    def test_growing_rgb444_uses_software_without_changing_quality_or_sampling(self):
        for quality, sampling in ((60, 0), (95, 0), (100, 0), (10, 1), (59, 1), (60, 1), (95, 1)):
            with self.subTest(quality=quality, sampling=sampling):
                self.lib.fallback_reset()
                self.lib.fallback_config(0, 0, 0, 0, 1)
                self.assertEqual(self.encode_direct(quality=quality, sampling=sampling, reserve_mode=0),
                                 (5, b'', 0))
                for field in (1, 4, 14, 15, 17):
                    self.assertEqual(self.lib.fallback_value(field), 0)
                self.assertEqual(self.lib.fallback_value(16), 1)
                self.assertEqual(self.lib.fallback_value(18), quality)
                self.assertEqual(self.lib.fallback_value(19), sampling)

    def test_growing_unsupported_input_dispatches_to_the_existing_software_codec(self):
        for options in ({'width': 319}, {'height': 232, 'sampling': 3}, {'pointer_offset': 1},
                        {'row_padding': 2, 'size_delta': 480}, {'dma_delta': -1}):
            with self.subTest(options=options):
                self.lib.fallback_reset()
                self.lib.fallback_config(0, 0, 0, 0, 1)
                self.assertEqual(self.encode_direct(reserve_mode=0, **options), (5, b'', 0))
                self.assertEqual(self.lib.fallback_value(1), 0)
                self.assertEqual(self.lib.fallback_value(4), 0)
                self.assertEqual(self.lib.fallback_value(16), 1)
                self.assertEqual(self.lib.fallback_value(17), 0)
        self.lib.fallback_reset()
        self.lib.fallback_config(0, 0, 0, 0, 0)
        self.assertEqual(self.encode_direct(reserve_mode=0), (5, b'', 0))
        self.assertEqual(self.lib.fallback_value(16), 1)

    def test_growing_releases_hardware_scratch_when_caller_reservation_fails(self):
        for reserve_mode, status in ((3, 3), (10, 10), (-2, 1), (-3, 1), (-4, 1)):
            with self.subTest(reserve_mode=reserve_mode):
                self.lib.fallback_reset()
                self.lib.fallback_config(0, 0, 0, 0, 1)
                self.assertEqual(self.encode_direct(reserve_mode=reserve_mode), (status, b'', 0))
                self.assertEqual(self.lib.fallback_value(4), 1)
                self.assertEqual(self.lib.fallback_value(16), 0)
                self.assertEqual(self.lib.fallback_value(17), 1)

    def test_growing_hardware_errors_free_scratch_before_software_fallback(self):
        for mask, cache_status, driver_status in ((1 << 1, 0, 0), (0, 5, 0), (0, 0, 7)):
            with self.subTest(mask=mask, cache_status=cache_status, driver_status=driver_status):
                self.lib.fallback_reset()
                self.lib.fallback_config(mask, 0, 0, driver_status, 1)
                self.lib.fallback_cache(cache_status, 0)
                self.assertEqual(self.encode_direct(reserve_mode=0), (5, b'', 0))
                self.assertEqual(self.lib.fallback_value(1), 1)
                self.assertEqual(self.lib.fallback_value(16), 1)
                self.assertEqual(self.lib.fallback_value(17), 0)

    def test_real_rgb_and_gray_cpu_results_decode_and_use_exact_cache(self):
        for color in (True, False):
            self.lib.fallback_reset()
            self.lib.fallback_config(1 << 1, 0, 0, 7, 1)
            result, jpeg = self.encode(color=color)
            self.assertEqual(result, 0)
            self.check_decoded(jpeg, (800, 480), color, sampling=1 if color else None)
            # Check the encoded SOF, not just the requested encoder option.
            position = 2
            while position < len(jpeg):
                self.assertEqual(jpeg[position], 0xff)
                marker = jpeg[position + 1]
                length = int.from_bytes(jpeg[position + 2:position + 4], 'big')
                if marker == 0xc0:
                    components = jpeg[position + 9]
                    self.assertEqual(components, 3 if color else 1)
                    if color:
                        self.assertEqual(jpeg[position + 11], 0x21)
                        self.assertEqual(jpeg[position + 14], 0x11)
                        self.assertEqual(jpeg[position + 17], 0x11)
                    break
                position += 2 + length
            else:
                self.fail('JPEG has no baseline SOF')
            self.assertEqual(self.lib.fallback_value(4), 0)
            self.assertEqual(self.lib.fallback_value(7), 0)
            self.assertEqual(self.lib.fallback_value(1), 1, 'CPU result must not use a second IDF allocation')
            self.assertEqual(self.lib.fallback_value(8), 0, 'CPU cache must remain separate from DMA output')
            self.assertEqual(self.lib.fallback_value(10), len(jpeg))
            self.assertEqual(self.lib.fallback_value(5), len(jpeg))
            self.assertEqual(self.lib.fallback_value(11), 1)
            self.assertLessEqual(self.lib.fallback_value(6), 1 << 20)

    def test_engine_oom_uses_validated_cpu_without_retry_until_reset(self):
        self.lib.fallback_engine(6)
        for _ in range(3):
            result, jpeg = self.encode(64, 48)
            self.assertEqual(result, 0)
            self.check_decoded(jpeg, (64, 48), True)
        self.assertEqual(self.lib.fallback_value(14), 1)
        self.assertEqual(self.lib.fallback_value(1), 0)
        self.assertEqual(self.lib.fallback_value(4), 0)
        self.lib.fallback_reset()
        self.lib.fallback_config(0, 0, 0, 0, 1)
        result, jpeg = self.encode(64, 48)
        self.assertEqual(result, 0)
        self.check_decoded(jpeg, (64, 48), True)
        self.assertEqual(self.lib.fallback_value(14), 1)
        self.assertEqual(self.lib.fallback_value(4), 1)

    def test_fresh_quality100_initializes_real_quantization_tables(self):
        self.lib.fallback_config(1 << 1, 0, 0, 7, 1)
        result, jpeg = self.encode(64, 48, quality=100)
        self.assertEqual(result, 0)
        self.check_decoded(jpeg, (64, 48), True)

    def test_hardware_output_oom_frees_partial_input_before_cpu_scratch(self):
        self.lib.fallback_config(1 << 2, 0, 0, 7, 1)
        result, jpeg = self.encode()
        self.assertEqual(result, 0)
        self.assertTrue(jpeg)
        self.assertEqual(self.lib.fallback_value(4), 0)
        self.assertEqual(self.lib.fallback_value(7), 0)

    def test_scratch_or_shrink_failure_clears_output_and_frees_original_once(self):
        for scratch, shrink in ((1, 0), (0, 2)):
            self.lib.fallback_reset()
            self.lib.fallback_config(1 << 1, scratch, 0, 7, 1)
            self.lib.fallback_shrink(shrink, 0)
            self.assertEqual(self.encode()[0], 6)
            self.assert_empty()
            self.assertEqual(self.lib.fallback_value(5), 0)
            self.assertEqual(self.lib.fallback_value(8), 0)
            self.assertEqual(self.lib.fallback_value(10), 0)

    def test_single_native_block_shrinks_in_place_without_another_allocation(self):
        self.lib.fallback_largest(655360)
        self.lib.fallback_config((1 << 64) - 1, 0, 0, 7, 1)
        self.lib.fallback_shrink(0, 1)
        result, jpeg = self.encode()
        self.assertEqual(result, 0)
        self.check_decoded(jpeg, (800, 480), True)
        self.assertEqual(self.lib.fallback_value(1), 1)
        self.assertEqual(self.lib.fallback_value(6), 655296)
        self.assertEqual(self.lib.fallback_value(5), len(jpeg))
        self.assertEqual(self.lib.fallback_output(), self.lib.fallback_value(12))
        self.assertEqual(self.lib.fallback_output(), self.lib.fallback_value(13))

    def test_shrink_move_keeps_new_unaligned_pointer_as_cpu_only_cache(self):
        self.lib.fallback_config(1 << 1, 0, 0, 7, 1)
        self.lib.fallback_shrink(1, 0)
        result, jpeg = self.encode(64, 48, quality=100)
        self.assertEqual(result, 0)
        self.check_decoded(jpeg, (64, 48), True)
        self.assertNotEqual(self.lib.fallback_output(), self.lib.fallback_value(12))
        self.assertEqual(self.lib.fallback_output(), self.lib.fallback_value(13))
        self.assertEqual(self.lib.fallback_output() % 64, 1)
        self.assertEqual(self.lib.fallback_value(5), len(jpeg))
        self.assertEqual(self.lib.fallback_value(8), 0)

    def test_repeated_cpu_encode_releases_previous_cache_before_next_scratch(self):
        self.lib.fallback_config((1 << 64) - 1, 0, 0, 7, 1)
        self.lib.fallback_shrink(0, 1)
        for quality in (60, 100, 60):
            result, jpeg = self.encode(64, 48, quality=quality)
            self.assertEqual(result, 0)
            self.check_decoded(jpeg, (64, 48), True)
            self.assertEqual(self.lib.fallback_value(5), len(jpeg))
            self.assertEqual(self.lib.fallback_value(10), len(jpeg))
        self.assertEqual(self.lib.fallback_value(3), 3)
        self.assertEqual(self.lib.fallback_value(11), 3)

    def test_shrink_failure_can_retry_without_poisoned_cache(self):
        self.lib.fallback_config((1 << 64) - 1, 0, 0, 7, 1)
        self.lib.fallback_shrink(2, 1)
        self.assertEqual(self.encode()[0], 6)
        self.assert_empty()
        self.assertEqual(self.lib.fallback_value(5), 0)
        self.lib.fallback_shrink(0, 1)
        result, jpeg = self.encode()
        self.assertEqual(result, 0)
        self.check_decoded(jpeg, (800, 480), True)
        self.assertEqual(self.lib.fallback_value(5), len(jpeg))

    def test_overflow_and_malformed_codec_results_never_escape(self):
        for fault, expected in ((1, 6), (2, 3), (3, 2), (4, 2), (5, 2)):
            self.lib.fallback_reset()
            self.lib.fallback_config(1 << 1, 0, fault, 7, 1)
            self.assertEqual(self.encode()[0], expected)
            self.assert_empty()
            self.assertEqual(self.lib.fallback_value(5), 0)

    def test_real_high_entropy_overflow_is_explicit_no_mem(self):
        state = 0x214c94
        data = bytearray()
        for _ in range(1280 * 720 * 2):
            state ^= (state << 13) & 0xffffffff
            state ^= state >> 17
            state ^= (state << 5) & 0xffffffff
            data.append(state & 255)
        # The 4:2:2 image fits the codec ceiling at 800x480; use a larger
        # frame for that boundary and the smaller frame for a fragmented heap.
        for largest, width, height, scratch in ((2 << 20, 1280, 720, 1 << 20),
                                                 (655360, 800, 480, 655296)):
            with self.subTest(largest=largest):
                self.lib.fallback_reset()
                self.lib.fallback_largest(largest)
                self.lib.fallback_config(1 << 1, 0, 0, 7, 1)
                self.assertEqual(self.encode(width, height, quality=100,
                                             data=bytes(data[:width * height * 2]))[0], 6)
                self.assertEqual(self.lib.fallback_value(9), scratch)
                self.assert_empty()
                self.assertEqual(self.lib.fallback_value(5), 0)

    def test_fragmented_655360_byte_native_block_encodes_real_lcd_frame(self):
        self.lib.fallback_largest(655360)
        self.lib.fallback_config(1 << 1, 0, 0, 7, 1)
        result, jpeg = self.encode()
        self.assertEqual(result, 0)
        self.assertEqual(self.lib.fallback_value(9), 655296)
        self.check_decoded(jpeg, (800, 480), True)
        self.assertEqual(self.lib.fallback_value(4), 0)
        self.assertLessEqual(self.lib.fallback_value(6), 655296)

    def test_tiny_native_blocks_fail_without_underflow_or_codec_calls(self):
        for largest in (0, 32, 64, 64 + 1023):
            with self.subTest(largest=largest):
                self.lib.fallback_reset()
                self.lib.fallback_largest(largest)
                self.lib.fallback_config(1 << 1, 0, 0, 7, 1)
                self.assertEqual(self.encode()[0], 6)
                self.assert_empty()
                self.assertEqual(self.lib.fallback_value(2), 0)
                self.assertEqual(self.lib.fallback_value(3), 0)

    def test_worker_cannot_enter_shared_imlib_fallback(self):
        self.lib.fallback_config(1 << 1, 0, 0, 7, 0)
        self.assertEqual(self.encode()[0], 6)
        self.assert_empty()
        self.assertEqual(self.lib.fallback_value(2), 0)
        self.assertEqual(self.lib.fallback_value(3), 0)

    def test_output_handoff_prevents_dirty_calloc_eviction_corrupting_entropy(self):
        ffmpeg = shutil.which('ffmpeg')
        if not ffmpeg:
            self.skipTest('FFmpeg required for independent strict entropy decoding')
        # Detailed source pattern ensures a real multi-cache-line entropy scan.
        raw = bytes((i * 37 + (i // 320) * 13) & 255 for i in range(320 * 240))
        self.lib.fallback_config(0, 0, 0, 0, 1)
        self.lib.fallback_cache(0, 0)
        result, reference = self.encode(320, 240, color=False, data=raw)
        self.assertEqual(result, 0)
        self.lib.fallback_cache(0, 1)
        for _ in range(3):
            self.lib.fallback_dirty()
            result, jpeg = self.encode(320, 240, color=False, data=raw)
            self.assertEqual(result, 0)
            self.assertEqual(jpeg, reference, 'Dirty-line eviction must not change even decodable entropy bytes')
            decoded = subprocess.run([ffmpeg, '-v', 'error', '-xerror', '-err_detect', 'explode',
                                      '-f', 'mjpeg', '-i', 'pipe:0', '-f', 'null', '-'],
                                     input=jpeg, capture_output=True)
            self.assertEqual(decoded.returncode, 0, decoded.stderr.decode())
            self.assertEqual(decoded.stderr, b'')
        self.assertEqual(self.lib.fallback_value(15), 4)
        self.assertEqual(self.lib.fallback_value(4), 4)
        self.assertEqual(self.lib.fallback_value(1), 2, 'Hot-path output reuses its owned aligned allocation')

    def test_output_handoff_failure_stops_before_dma_and_does_not_fall_back(self):
        self.lib.fallback_config(0, 0, 0, 0, 1)
        self.lib.fallback_cache(5, 1)
        self.assertEqual(self.encode(320, 240)[0], 5)
        self.assert_empty()
        self.assertEqual(self.lib.fallback_value(15), 1)
        self.assertEqual(self.lib.fallback_value(4), 0)
        self.assertEqual(self.lib.fallback_value(3), 0)
        self.lib.fallback_cache(0, 0)
        self.assertEqual(self.encode(320, 240)[0], 0)
        self.assertEqual(self.lib.fallback_value(15), 2)
        self.assertEqual(self.lib.fallback_value(4), 1)
        self.assertEqual(self.lib.fallback_value(1), 2)

    def test_cpu_fallback_never_synchronizes_the_hardware_output(self):
        self.lib.fallback_config(1 << 2, 0, 0, 0, 1)
        self.lib.fallback_cache(5, 1)
        result, jpeg = self.encode(320, 240)
        self.assertEqual(result, 0)
        self.check_decoded(jpeg, (320, 240), True)
        self.assertEqual(self.lib.fallback_value(15), 0)
        self.assertEqual(self.lib.fallback_value(4), 0)
        self.assertEqual(self.lib.fallback_value(3), 1)

    def test_hardware_process_failure_never_falls_back(self):
        self.lib.fallback_config(0, 0, 0, 7, 1)
        self.assertEqual(self.encode(64, 48)[0], 7)
        self.assert_empty()
        self.assertEqual(self.lib.fallback_value(4), 1)
        self.assertEqual(self.lib.fallback_value(2), 0)
        self.assertEqual(self.lib.fallback_value(3), 0)

    def test_cpu_cache_can_transition_back_to_aligned_hardware_buffers(self):
        for move in (0, 1):
            with self.subTest(move=move):
                self.lib.fallback_reset()
                self.lib.fallback_config(1 << 1, 0, 0, 7, 1)
                self.lib.fallback_shrink(move, 0)
                self.assertEqual(self.encode()[0], 0)
                calls = self.lib.fallback_value(1)
                cpu_calls = self.lib.fallback_value(3)
                self.lib.fallback_config(0, 0, 0, 0, 1)
                result, jpeg = self.encode(320, 240)
                self.assertEqual(result, 0)
                self.check_decoded(jpeg, (320, 240), True)
                self.assertEqual(self.lib.fallback_value(1), calls + 2)
                self.assertEqual(self.lib.fallback_value(4), 1)
                self.assertEqual(self.lib.fallback_value(3), cpu_calls)
                self.assertGreaterEqual(self.lib.fallback_value(7), 320 * 240 * 2)
                self.assertGreaterEqual(self.lib.fallback_value(8), 320 * 240 * 3 + 4096)
                self.assertEqual(self.lib.fallback_value(10), 0)
                self.assertEqual(self.lib.fallback_value(5), self.lib.fallback_value(7) + self.lib.fallback_value(8))
                # Larger capture exhausts hardware input; CPU may re-enter
                # after freeing both hardware caches without retaining either.
                self.lib.fallback_config(1 << (calls + 3), 0, 0, 7, 1)
                result, jpeg = self.encode()
                self.assertEqual(result, 0)
                self.check_decoded(jpeg, (800, 480), True)
                self.assertEqual(self.lib.fallback_value(3), cpu_calls + 1)
                self.assertEqual(self.lib.fallback_value(7), 0)
                self.assertEqual(self.lib.fallback_value(8), 0)
                self.assertEqual(self.lib.fallback_value(5), len(jpeg))


if __name__ == '__main__':
    unittest.main()
