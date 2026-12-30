/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * TensorFlow Lite for Microcontrollers inference module (`tflite`).
 *
 * This is a pure inference engine: it loads a `.tflite` flatbuffer, runs the
 * TFLM interpreter, and exposes the input/output tensors (with their
 * quantization parameters) to Python. Pre- and post-processing (image
 * normalization, YOLO decoding, NMS, ...) are intentionally kept out of this
 * module and live in MicroPython example/library code so they can be edited
 * without rebuilding firmware.
 *
 * Public API (usage-compatible with the OpenMV `ml` module):
 *   import tflite
 *   m = tflite.Model("model.tflite", postprocess=None)
 *   out = m.predict([input])          # input: ulab ndarray or callable
 *   m.input_shape, m.input_scale, m.input_zero_point, m.input_dtype
 *   m.output_shape, m.output_scale, m.output_zero_point, m.output_dtype
 *   m.len   # model size in bytes
 *   m.ram   # tensor arena size in bytes
 */

#include <cmath>
#include <cstdint>
#include <cstring>
#include "py_libs_model.h"
#include "py_libs.h"
extern "C" {
#include "py/binary.h"
#include "py/mperrno.h"
#include "py/objtuple.h"
#include "py/runtime.h"
#include "ulab/code/ndarray.h"
}

typedef struct {
    mp_obj_base_t base;
    py_libs_owner_t *owner;
    size_t size, arena_size, inputs_size, outputs_size;
    mp_obj_tuple_t *input_shape, *input_scale, *input_zero_point, *input_dtype;
    mp_obj_tuple_t *output_shape, *output_scale, *output_zero_point, *output_dtype;
    mp_obj_t postprocess;
} py_tflite_model_obj_t;
extern const mp_obj_type_t py_tflite_model_type;

static char tflite_dtype_char(esp_vision_libs_dtype_t type)
{
    switch (type) {
    case ESP_VISION_LIBS_U8: return 'B';
    case ESP_VISION_LIBS_I8: return 'b';
    case ESP_VISION_LIBS_U16: return 'H';
    case ESP_VISION_LIBS_I16: return 'h';
    case ESP_VISION_LIBS_F32: return 'f';
    default: mp_raise_ValueError(MP_ERROR_TEXT("Unsupported tensor data type"));
    }
}

static size_t tflite_dtype_size(char dtype)
{
    switch (dtype) {
    case 'f': return 4;
    case 'H':
    case 'h': return 2;
    default:  return 1;
    }
}

static size_t tflite_shape_elements(const mp_obj_tuple_t *shape)
{
    if (shape->len < 1) {
        mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("Unexpected tensor shape"));
    }
    size_t n = mp_obj_get_int(shape->items[0]);
    for (size_t i = 1; i < shape->len; i++) {
        n *= mp_obj_get_int(shape->items[i]);
    }
    return n;
}

static mp_obj_t tflite_dtype_str_tuple(const mp_obj_tuple_t *dtypes)
{
    mp_obj_tuple_t *out = (mp_obj_tuple_t *) MP_OBJ_TO_PTR(mp_obj_new_tuple(dtypes->len, NULL));
    for (size_t i = 0; i < dtypes->len; i++) {
        char c = (char) mp_obj_get_int(dtypes->items[i]);
        out->items[i] = mp_obj_new_str(&c, 1);
    }
    return MP_OBJ_FROM_PTR(out);
}

static void tflite_tensor_meta(py_tflite_model_obj_t *self, esp_vision_libs_tensor_direction_t direction,
                               size_t count, mp_obj_tuple_t **shapes, mp_obj_tuple_t **scales, mp_obj_tuple_t **zero_points, mp_obj_tuple_t **dtypes)
{
    *shapes = (mp_obj_tuple_t *)MP_OBJ_TO_PTR(mp_obj_new_tuple(count, nullptr));
    *scales = (mp_obj_tuple_t *)MP_OBJ_TO_PTR(mp_obj_new_tuple(count, nullptr));
    *zero_points = (mp_obj_tuple_t *)MP_OBJ_TO_PTR(mp_obj_new_tuple(count, nullptr));
    *dtypes = (mp_obj_tuple_t *)MP_OBJ_TO_PTR(mp_obj_new_tuple(count, nullptr));
    for (size_t i = 0; i < count; ++i) {
        esp_vision_libs_tensor_info_t tensor;
        py_libs_check(esp_vision_libs_model_get_tensor_info(self->owner->model, direction, i, &tensor));
        mp_obj_tuple_t *shape = (mp_obj_tuple_t *)MP_OBJ_TO_PTR(mp_obj_new_tuple(tensor.rank, nullptr));
        for (size_t j = 0; j < tensor.rank; ++j) {
            shape->items[j] = mp_obj_new_int(tensor.dimensions[j]);
        }
        float scale = 1;
        int32_t zero = 0;
        const auto &q = tensor.quantization;
        if (q.kind == ESP_VISION_LIBS_QUANT_AFFINE) {
            if (q.count != 1 || q.axis != -1 || !q.scales || !q.zero_points ||
                    !std::isfinite(q.scales[0]) || q.scales[0] <= 0) {
                mp_raise_ValueError(MP_ERROR_TEXT("Expected scalar tensor quantization"));
            }
            scale = q.scales[0];
            zero = q.zero_points[0];
        } else if (q.kind != ESP_VISION_LIBS_QUANT_NONE || q.count != 0) {
            mp_raise_ValueError(MP_ERROR_TEXT("Unsupported tensor quantization"));
        }
        (*shapes)->items[i] = MP_OBJ_FROM_PTR(shape);
        (*scales)->items[i] = mp_obj_new_float(scale);
        (*zero_points)->items[i] = mp_obj_new_int(zero);
        (*dtypes)->items[i] = mp_obj_new_int(tflite_dtype_char(tensor.dtype));
    }
}

static mp_obj_t tflite_process_input(py_tflite_model_obj_t *self, mp_obj_t arg, esp_vision_libs_tensor_view_t *views)
{
    if (!mp_obj_is_type(arg, &mp_type_list)) {
        mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("Expected a list of inputs"));
    }
    mp_obj_list_t *inputs = (mp_obj_list_t *) MP_OBJ_TO_PTR(arg);
    if (inputs->len != self->inputs_size) {
        mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("Wrong number of inputs"));
    }

    mp_obj_list_t *buffers = (mp_obj_list_t *)MP_OBJ_TO_PTR(mp_obj_new_list(self->inputs_size, nullptr));
    for (size_t i = 0; i < self->inputs_size; i++) {
        mp_obj_tuple_t *shape = (mp_obj_tuple_t *) MP_OBJ_TO_PTR(self->input_shape->items[i]);
        size_t elements = tflite_shape_elements(shape);
        int dtype = mp_obj_get_int(self->input_dtype->items[i]);
        float inv_scale = 1.0f / mp_obj_get_float_to_f(self->input_scale->items[i]);
        int zero_point = mp_obj_get_int(self->input_zero_point->items[i]);
        mp_obj_t item = inputs->items[i];
        size_t bytes = elements * tflite_dtype_size(dtype);
        buffers->items[i] = mp_obj_new_bytearray_by_ref(bytes, m_new0(uint8_t, bytes));
        mp_buffer_info_t storage;
        mp_get_buffer_raise(buffers->items[i], &storage, MP_BUFFER_WRITE);
        void *buffer = storage.buf;
        views[i] = {buffer, storage.len};

        if (mp_obj_is_callable(item)) {
            // The callable fills the raw tensor buffer itself.
            mp_obj_t fargs[3] = {
                buffers->items[i],
                MP_OBJ_FROM_PTR(shape),
                mp_obj_new_int(dtype),
            };
            mp_call_function_n_kw(item, 3, 0, fargs);
            continue;
        }

        if (!mp_obj_is_type(item, &ulab_ndarray_type)) {
            mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("Input must be an ndarray or a callable"));
        }
        ndarray_obj_t *src = (ndarray_obj_t *) MP_OBJ_TO_PTR(item);
        if (src->len != elements) {
            mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("Input shape does not match model input"));
        }

        switch (dtype) {
        case 'f': {
            float *dst = (float *) buffer;
            for (size_t k = 0; k < elements; k++) {
                dst[k] = ndarray_get_float_index(src->array, src->dtype, k);
            }
            break;
        }
        case 'b': {
            int8_t *dst = (int8_t *) buffer;
            for (size_t k = 0; k < elements; k++) {
                dst[k] = (int8_t)(ndarray_get_float_index(src->array, src->dtype, k) * inv_scale + zero_point);
            }
            break;
        }
        case 'B': {
            uint8_t *dst = (uint8_t *) buffer;
            for (size_t k = 0; k < elements; k++) {
                dst[k] = (uint8_t)(ndarray_get_float_index(src->array, src->dtype, k) * inv_scale + zero_point);
            }
            break;
        }
        case 'h': {
            int16_t *dst = (int16_t *) buffer;
            for (size_t k = 0; k < elements; k++) {
                dst[k] = (int16_t)(ndarray_get_float_index(src->array, src->dtype, k) * inv_scale + zero_point);
            }
            break;
        }
        case 'H': {
            uint16_t *dst = (uint16_t *) buffer;
            for (size_t k = 0; k < elements; k++) {
                dst[k] = (uint16_t)(ndarray_get_float_index(src->array, src->dtype, k) * inv_scale + zero_point);
            }
            break;
        }
        default:
            mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("Unsupported input data type"));
        }
    }
    return MP_OBJ_FROM_PTR(buffers);
}

static mp_obj_t tflite_process_output(py_tflite_model_obj_t *self, esp_vision_libs_tensor_buffer_t *outputs)
{
    mp_obj_list_t *out = (mp_obj_list_t *) MP_OBJ_TO_PTR(mp_obj_new_list(self->outputs_size, NULL));
    for (size_t i = 0; i < self->outputs_size; i++) {
        mp_obj_tuple_t *shape_tuple = (mp_obj_tuple_t *) MP_OBJ_TO_PTR(self->output_shape->items[i]);
        uint8_t ndim = shape_tuple->len;
        size_t shape[ULAB_MAX_DIMS] = {};

        if (ndim > ULAB_MAX_DIMS) {
            ndim = 1;
            shape[ULAB_MAX_DIMS - 1] = tflite_shape_elements(shape_tuple);
        } else {
            for (uint8_t j = 0; j < ndim; j++) {
                shape[ULAB_MAX_DIMS - ndim + j] = mp_obj_get_int(shape_tuple->items[j]);
            }
        }

        char dtype = (char) mp_obj_get_int(self->output_dtype->items[i]);
        ndarray_obj_t *arr = ndarray_new_dense_ndarray(ndim, shape, (uint8_t) dtype);
        outputs[i] = {arr->array, arr->len * arr->itemsize, 0, 0};
        out->items[i] = MP_OBJ_FROM_PTR(arr);
    }
    return MP_OBJ_FROM_PTR(out);
}

static mp_obj_t py_tflite_model_predict(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args)
{
    enum { ARG_callback };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_callback, MP_ARG_OBJ | MP_ARG_KW_ONLY, {.u_rom_obj = MP_ROM_NONE} },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args - 2, pos_args + 2, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    py_tflite_model_obj_t *self = (py_tflite_model_obj_t *) MP_OBJ_TO_PTR(pos_args[0]);

    mp_obj_t callback = args[ARG_callback].u_obj;
    bool post = (callback != mp_const_none) || (self->postprocess != mp_const_none);

    py_libs_owner_active(self->owner);
    esp_vision_libs_tensor_view_t *inputs = m_new(esp_vision_libs_tensor_view_t, self->inputs_size);
    mp_obj_t input_buffers = tflite_process_input(self, pos_args[1], inputs);
    // A user input callable can deinitialize the model. Recheck before using it.
    py_libs_owner_active(self->owner);
    esp_vision_libs_tensor_buffer_t *outputs = m_new(esp_vision_libs_tensor_buffer_t, self->outputs_size);
    mp_obj_t output = tflite_process_output(self, outputs);
    py_libs_check(esp_vision_libs_model_run(self->owner->model, inputs, self->inputs_size, outputs, self->outputs_size));
    (void)input_buffers;

    if (post) {
        mp_obj_t fargs[3] = { MP_OBJ_FROM_PTR(self), pos_args[1], output };
        mp_obj_t fn = (callback != mp_const_none) ? callback : self->postprocess;
        output = mp_call_function_n_kw(fn, 3, 0, fargs);
    }
    return output;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(py_tflite_model_predict_obj, 2, py_tflite_model_predict);

static mp_obj_t py_tflite_model_deinit(mp_obj_t self_in)
{
    auto *self = (py_tflite_model_obj_t *)MP_OBJ_TO_PTR(self_in);
    py_libs_check(py_libs_owner_close(&self->owner));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(py_tflite_model_deinit_obj, py_tflite_model_deinit);

// GC cannot report BUSY to a caller. The owner registry keeps borrowed
// model bytes alive until reset can retry the release.
static mp_obj_t py_tflite_model_finalize(mp_obj_t self_in)
{
    py_tflite_model_obj_t *self = (py_tflite_model_obj_t *)MP_OBJ_TO_PTR(self_in);
    (void)py_libs_owner_close(&self->owner);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(py_tflite_model_finalize_obj, py_tflite_model_finalize);

static mp_obj_t py_tflite_model_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw,
                                         const mp_obj_t *all_args)
{
    enum { ARG_path, ARG_postprocess };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_path, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_postprocess, MP_ARG_OBJ | MP_ARG_KW_ONLY, {.u_rom_obj = MP_ROM_NONE} },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    py_tflite_model_obj_t *self =
        mp_obj_malloc_with_finaliser(py_tflite_model_obj_t, (const mp_obj_type_t *) &py_tflite_model_type);
    self->owner = nullptr;
    self->postprocess = args[ARG_postprocess].u_obj;
    self->owner = py_libs_owner_new(0);
    py_libs_owner_guard_t guard;
    py_libs_owner_guard(&guard, &self->owner);
    py_libs_owner_asset(self->owner, 0, mp_obj_str_get_str(args[ARG_path].u_obj));
    py_libs_owner_load(self->owner, ESP_VISION_LIBS_TFLITE);
    esp_vision_libs_model_info_t info;
    py_libs_check(esp_vision_libs_model_get_info(self->owner->model, &info));
    self->size = info.weights_size_bytes;
    self->arena_size = info.arena_bytes;
    self->inputs_size = info.input_count;
    self->outputs_size = info.output_count;
    tflite_tensor_meta(self, ESP_VISION_LIBS_INPUT, self->inputs_size,
                       &self->input_shape, &self->input_scale, &self->input_zero_point, &self->input_dtype);
    tflite_tensor_meta(self, ESP_VISION_LIBS_OUTPUT, self->outputs_size,
                       &self->output_shape, &self->output_scale, &self->output_zero_point, &self->output_dtype);
    nlr_pop_jump_callback(false);
    return MP_OBJ_FROM_PTR(self);
}

static void py_tflite_model_attr(mp_obj_t self_in, qstr attr, mp_obj_t *dest)
{
    py_tflite_model_obj_t *self = (py_tflite_model_obj_t *) MP_OBJ_TO_PTR(self_in);
    if (dest[0] != MP_OBJ_NULL) {
        return;  // read-only attributes
    }
    switch (attr) {
    case MP_QSTR_len:               dest[0] = mp_obj_new_int(self->size); break;
    case MP_QSTR_ram:               dest[0] = mp_obj_new_int(self->arena_size); break;
    case MP_QSTR_input_shape:       dest[0] = MP_OBJ_FROM_PTR(self->input_shape); break;
    case MP_QSTR_input_scale:       dest[0] = MP_OBJ_FROM_PTR(self->input_scale); break;
    case MP_QSTR_input_zero_point:  dest[0] = MP_OBJ_FROM_PTR(self->input_zero_point); break;
    case MP_QSTR_input_dtype:       dest[0] = tflite_dtype_str_tuple(self->input_dtype); break;
    case MP_QSTR_output_shape:      dest[0] = MP_OBJ_FROM_PTR(self->output_shape); break;
    case MP_QSTR_output_scale:      dest[0] = MP_OBJ_FROM_PTR(self->output_scale); break;
    case MP_QSTR_output_zero_point: dest[0] = MP_OBJ_FROM_PTR(self->output_zero_point); break;
    case MP_QSTR_output_dtype:      dest[0] = tflite_dtype_str_tuple(self->output_dtype); break;
    case MP_QSTR_postprocess:       dest[0] = self->postprocess; break;
    default:                        dest[1] = MP_OBJ_SENTINEL; break;  // continue in locals_dict
    }
}

static const mp_rom_map_elem_t py_tflite_model_locals_dict_table[] = {
    { MP_ROM_QSTR(MP_QSTR___del__), MP_ROM_PTR(&py_tflite_model_finalize_obj) },
    { MP_ROM_QSTR(MP_QSTR_deinit),  MP_ROM_PTR(&py_tflite_model_deinit_obj) },
    { MP_ROM_QSTR(MP_QSTR_predict), MP_ROM_PTR(&py_tflite_model_predict_obj) },
};
static MP_DEFINE_CONST_DICT(py_tflite_model_locals_dict, py_tflite_model_locals_dict_table);

MP_DEFINE_CONST_OBJ_TYPE(
    py_tflite_model_type,
    MP_QSTR_Model,
    MP_TYPE_FLAG_NONE,
    make_new, reinterpret_cast<const void *>(py_tflite_model_make_new),
    attr, reinterpret_cast<const void *>(py_tflite_model_attr),
    locals_dict, &py_tflite_model_locals_dict
);

static const mp_rom_map_elem_t tflite_module_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_tflite) },
    { MP_ROM_QSTR(MP_QSTR_Model),    MP_ROM_PTR(&py_tflite_model_type) },
};
static MP_DEFINE_CONST_DICT(tflite_module_globals, tflite_module_globals_table);

extern "C" const mp_obj_module_t tflite_module = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *) &tflite_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_tflite, tflite_module);
