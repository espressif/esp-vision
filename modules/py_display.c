/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <stdint.h>

#include "esp_err.h"

#include "py/nlr.h"
#include "py/mperrno.h"
#include "py/obj.h"
#include "py/runtime.h"

#include "display.h"
#include "fb_alloc.h"
#include "py_helper.h"
#include "py_image_view.h"

typedef struct {
    mp_obj_base_t base;
    bool active;
} esp_vision_display_obj_t;

// The board display is a singleton, but each Display() call creates a Python
// wrapper.  Keep ownership with the newest live wrapper so a delayed finaliser
// from an earlier raw-REPL script cannot tear down the display reused by the
// next script.
static esp_vision_display_obj_t *s_display_owner;

typedef struct {
    nlr_jump_callback_node_t callback;
    bool marked;
} py_display_fb_alloc_cleanup_t;

static void py_display_fb_alloc_cleanup(void *ctx_in)
{
    py_display_fb_alloc_cleanup_t *ctx = ctx_in;
    if (ctx->marked) {
        fb_alloc_free_till_mark();
        ctx->marked = false;
    }
}

static void py_display_raise_esp_err(esp_err_t err)
{
    switch (err) {
    case ESP_ERR_TIMEOUT:
        mp_raise_OSError(MP_ETIMEDOUT);
    case ESP_ERR_INVALID_ARG:
        mp_raise_OSError(MP_EINVAL);
    case ESP_ERR_INVALID_STATE:
        mp_raise_OSError(MP_EBUSY);
    case ESP_ERR_NO_MEM:
        mp_raise_OSError(MP_ENOMEM);
    default:
        break;
    }
    mp_raise_msg_varg(&mp_type_OSError, MP_ERROR_TEXT("display error: %s"), esp_err_to_name(err));
}

static mp_obj_t py_display_make_new(const mp_obj_type_t *type,
                                    size_t n_args,
                                    size_t n_kw,
                                    const mp_obj_t *all_args)
{
    enum {
        ARG_width,
        ARG_height,
        ARG_refresh,
        ARG_backlight,
        ARG_worker_core,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_width, MP_ARG_INT, {.u_int = 0}},
        {MP_QSTR_height, MP_ARG_INT, {.u_int = 0}},
        {MP_QSTR_refresh, MP_ARG_INT, {.u_int = 60}},
        {MP_QSTR_backlight, MP_ARG_INT | MP_ARG_KW_ONLY, {.u_int = 100}},
        {MP_QSTR_worker_core, MP_ARG_INT | MP_ARG_KW_ONLY, {.u_int = 0}},
    };

    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    (void)args[ARG_refresh];
    if (args[ARG_worker_core].u_int < 0 || args[ARG_worker_core].u_int > INT32_MAX) {
        mp_raise_ValueError(MP_ERROR_TEXT("worker_core is out of range"));
    }

    // Allocate the wrapper before touching the singleton.  If this allocation
    // triggers GC, the previous owner's finaliser runs first and the hardware
    // is then initialized from a clean state below.
    esp_vision_display_obj_t *self = mp_obj_malloc_with_finaliser(esp_vision_display_obj_t, type);
    memset(self, 0, sizeof(*self));
    self->base.type = type;

    esp_err_t ret = esp_vision_display_init((uint32_t)args[ARG_width].u_int,
                                            (uint32_t)args[ARG_height].u_int,
                                            (uint32_t)args[ARG_backlight].u_int,
                                            (int32_t)args[ARG_worker_core].u_int);
    if (ret != ESP_OK) {
        py_display_raise_esp_err(ret);
    }

    self->active = true;
    s_display_owner = self;
    return MP_OBJ_FROM_PTR(self);
}

static void py_display_ensure_ready(void)
{
    if (!esp_vision_display_is_ready()) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("display is not initialized"));
    }
}

static mp_obj_t py_display_finalizer(mp_obj_t self_in)
{
    esp_vision_display_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->active) {
        self->active = false;
        if (s_display_owner == self) {
            (void)esp_vision_display_try_deinit();
            s_display_owner = NULL;
        }
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(py_display_finalizer_obj, py_display_finalizer);

static mp_obj_t py_display_deinit(mp_obj_t self_in)
{
    esp_vision_display_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (!self->active || s_display_owner != self) {
        self->active = false;
        return mp_const_none;
    }

    esp_err_t ret = esp_vision_display_deinit();
    if (!esp_vision_display_has_native_resources()) {
        self->active = false;
        if (s_display_owner == self) {
            s_display_owner = NULL;
        }
    }
    if (ret != ESP_OK) {
        py_display_raise_esp_err(ret);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(py_display_deinit_obj, py_display_deinit);

static mp_obj_t py_display_width(mp_obj_t self_in)
{
    (void)self_in;
    py_display_ensure_ready();
    return mp_obj_new_int_from_uint(esp_vision_display_get_width());
}
static MP_DEFINE_CONST_FUN_OBJ_1(py_display_width_obj, py_display_width);

static mp_obj_t py_display_height(mp_obj_t self_in)
{
    (void)self_in;
    py_display_ensure_ready();
    return mp_obj_new_int_from_uint(esp_vision_display_get_height());
}
static MP_DEFINE_CONST_FUN_OBJ_1(py_display_height_obj, py_display_height);

static mp_obj_t py_display_backlight(size_t n_args, const mp_obj_t *args)
{
    py_display_ensure_ready();

    if (n_args == 1) {
        return mp_obj_new_int_from_uint(esp_vision_display_get_backlight());
    }

    esp_err_t ret = esp_vision_display_set_backlight((uint32_t)mp_obj_get_int(args[1]));
    if (ret != ESP_OK) {
        py_display_raise_esp_err(ret);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(py_display_backlight_obj, 1, 2, py_display_backlight);

static mp_obj_t py_display_clear(size_t n_args, const mp_obj_t *args)
{
    py_display_ensure_ready();
    bool display_off = (n_args > 1) && mp_obj_is_true(args[1]);
    esp_err_t ret = esp_vision_display_clear(display_off);
    if (ret != ESP_OK) {
        py_display_raise_esp_err(ret);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(py_display_clear_obj, 1, 2, py_display_clear);

static mp_obj_t py_display_write_common(size_t n_args,
                                        const mp_obj_t *pos_args,
                                        mp_map_t *kw_args,
                                        bool asynchronous)
{
    enum {
        ARG_image,
        ARG_x,
        ARG_y,
        ARG_x_scale,
        ARG_y_scale,
        ARG_roi,
        ARG_fit,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_image, MP_ARG_OBJ | MP_ARG_REQUIRED, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_x, MP_ARG_INT | MP_ARG_KW_ONLY, {.u_int = 0}},
        {MP_QSTR_y, MP_ARG_INT | MP_ARG_KW_ONLY, {.u_int = 0}},
        {MP_QSTR_x_scale, MP_ARG_OBJ | MP_ARG_KW_ONLY, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_y_scale, MP_ARG_OBJ | MP_ARG_KW_ONLY, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_roi, MP_ARG_OBJ | MP_ARG_KW_ONLY, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_fit, MP_ARG_BOOL | MP_ARG_KW_ONLY, {.u_bool = true}},
    };

    (void)pos_args[0];
    py_display_ensure_ready();

    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args - 1, pos_args + 1, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    py_display_fb_alloc_cleanup_t cleanup = {
        .marked = false,
    };
    nlr_push_jump_callback(&cleanup.callback, py_display_fb_alloc_cleanup);
    fb_alloc_mark();
    cleanup.marked = true;
    image_t *img = py_helper_arg_to_image(args[ARG_image].u_obj, ARG_IMAGE_ANY | ARG_IMAGE_ALLOC);
    rectangle_t roi = py_helper_arg_to_roi(args[ARG_roi].u_obj, img);

    const esp_vision_libs_rect_t area = {.x = roi.x, .y = roi.y, .width = roi.w, .height = roi.h};
    esp_vision_display_draw_config_t config = {
        .x = args[ARG_x].u_int,
        .y = args[ARG_y].u_int,
        .x_scale = 1.0f,
        .y_scale = 1.0f,
        .fit = args[ARG_fit].u_bool,
        .roi = &area,
    };
    py_helper_arg_to_scale(args[ARG_x_scale].u_obj, args[ARG_y_scale].u_obj, &config.x_scale, &config.y_scale);

    esp_vision_display_ticket_t ticket = 0;
    esp_vision_image_source_t source;
    esp_err_t ret = ESP_ERR_NOT_SUPPORTED;
    if (py_image_borrow_source(img, &source)) {
        ret = asynchronous ? esp_vision_display_write_async(&source, &config, &ticket) :
              esp_vision_display_write(&source, &config);
    }
    nlr_pop_jump_callback(true);
    if (ret != ESP_OK) {
        py_display_raise_esp_err(ret);
    }

    return asynchronous ? mp_obj_new_int_from_ull(ticket) : mp_const_none;
}

static mp_obj_t py_display_write(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args)
{
    return py_display_write_common(n_args, pos_args, kw_args, false);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(py_display_write_obj, 1, py_display_write);

static mp_obj_t py_display_write_async(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args)
{
    return py_display_write_common(n_args, pos_args, kw_args, true);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(py_display_write_async_obj, 1, py_display_write_async);

static uint32_t py_display_parse_timeout(mp_obj_t timeout_obj)
{
    if (timeout_obj == mp_const_none) {
        return ESP_VISION_DISPLAY_WAIT_FOREVER;
    }
    const long long timeout_ms = mp_obj_get_ll(timeout_obj);
    if (timeout_ms < 0 || (uint64_t)timeout_ms >= UINT32_MAX) {
        mp_raise_ValueError(MP_ERROR_TEXT("timeout_ms must be between 0 and 4294967294"));
    }
    return (uint32_t)timeout_ms;
}

static mp_obj_t py_display_wait(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args)
{
    enum {
        ARG_ticket,
        ARG_timeout_ms,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_ticket, MP_ARG_OBJ | MP_ARG_REQUIRED, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_timeout_ms, MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE}},
    };
    py_display_ensure_ready();
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args - 1, pos_args + 1, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);
    const long long raw_ticket = mp_obj_get_ll(args[ARG_ticket].u_obj);
    if (raw_ticket <= 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("ticket must be a positive integer"));
    }
    esp_err_t ret = esp_vision_display_wait((esp_vision_display_ticket_t)raw_ticket,
                                            py_display_parse_timeout(args[ARG_timeout_ms].u_obj));
    if (ret != ESP_OK) {
        py_display_raise_esp_err(ret);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(py_display_wait_obj, 1, py_display_wait);

static mp_obj_t py_display_flush(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args)
{
    enum {
        ARG_timeout_ms,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_timeout_ms, MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE}},
    };
    py_display_ensure_ready();
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args - 1, pos_args + 1, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);
    esp_err_t ret = esp_vision_display_flush(py_display_parse_timeout(args[ARG_timeout_ms].u_obj));
    if (ret != ESP_OK) {
        py_display_raise_esp_err(ret);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(py_display_flush_obj, 0, py_display_flush);

static mp_obj_t py_display_set_worker_core(mp_obj_t self_in, mp_obj_t core_obj)
{
    (void)self_in;
    py_display_ensure_ready();
    const long long core = mp_obj_get_ll(core_obj);
    if (core < INT32_MIN || core > INT32_MAX) {
        mp_raise_ValueError(MP_ERROR_TEXT("core is out of range"));
    }
    esp_err_t ret = esp_vision_display_set_worker_core((int32_t)core);
    if (ret != ESP_OK) {
        py_display_raise_esp_err(ret);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(py_display_set_worker_core_obj, py_display_set_worker_core);

static mp_obj_t py_display_media_info(mp_obj_t self_in)
{
    (void)self_in;
    esp_vision_display_media_info_t info = {0};
    esp_err_t ret = esp_vision_display_get_media_info(&info);
    if (ret != ESP_OK) {
        py_display_raise_esp_err(ret);
    }
    mp_obj_t result = mp_obj_new_dict(10);
    mp_obj_dict_store(result, MP_OBJ_NEW_QSTR(MP_QSTR_configured_core), mp_obj_new_int(info.configured_core));
    mp_obj_dict_store(result, MP_OBJ_NEW_QSTR(MP_QSTR_worker_core), mp_obj_new_int(info.worker_core));
    mp_obj_dict_store(result, MP_OBJ_NEW_QSTR(MP_QSTR_task_stack_bytes), mp_obj_new_int_from_uint(info.task_stack_bytes));
    mp_obj_dict_store(result, MP_OBJ_NEW_QSTR(MP_QSTR_stack_high_water_bytes), mp_obj_new_int_from_uint(info.stack_high_water_bytes));
    mp_obj_dict_store(result, MP_OBJ_NEW_QSTR(MP_QSTR_task_priority), mp_obj_new_int_from_uint(info.task_priority));
    mp_obj_dict_store(result, MP_OBJ_NEW_QSTR(MP_QSTR_frame_count), mp_obj_new_int_from_uint(info.frame_count));
    mp_obj_dict_store(result, MP_OBJ_NEW_QSTR(MP_QSTR_frame_storage_bytes), mp_obj_new_int_from_ull(info.frame_storage_bytes));
    mp_obj_dict_store(result, MP_OBJ_NEW_QSTR(MP_QSTR_active_leases), mp_obj_new_int_from_uint(info.active_leases));
    mp_obj_dict_store(result, MP_OBJ_NEW_QSTR(MP_QSTR_job_active), mp_obj_new_bool(info.job_active));
    mp_obj_dict_store(result, MP_OBJ_NEW_QSTR(MP_QSTR_job_quarantined), mp_obj_new_bool(info.job_quarantined));
    return result;
}
static MP_DEFINE_CONST_FUN_OBJ_1(py_display_media_info_obj, py_display_media_info);

static const mp_rom_map_elem_t py_display_locals_dict_table[] = {
    {MP_ROM_QSTR(MP_QSTR___del__), MP_ROM_PTR(&py_display_finalizer_obj)},
    {MP_ROM_QSTR(MP_QSTR_deinit), MP_ROM_PTR(&py_display_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_width), MP_ROM_PTR(&py_display_width_obj)},
    {MP_ROM_QSTR(MP_QSTR_height), MP_ROM_PTR(&py_display_height_obj)},
    {MP_ROM_QSTR(MP_QSTR_clear), MP_ROM_PTR(&py_display_clear_obj)},
    {MP_ROM_QSTR(MP_QSTR_backlight), MP_ROM_PTR(&py_display_backlight_obj)},
    {MP_ROM_QSTR(MP_QSTR_write), MP_ROM_PTR(&py_display_write_obj)},
    {MP_ROM_QSTR(MP_QSTR_write_async), MP_ROM_PTR(&py_display_write_async_obj)},
    {MP_ROM_QSTR(MP_QSTR_wait), MP_ROM_PTR(&py_display_wait_obj)},
    {MP_ROM_QSTR(MP_QSTR_flush), MP_ROM_PTR(&py_display_flush_obj)},
    {MP_ROM_QSTR(MP_QSTR_set_worker_core), MP_ROM_PTR(&py_display_set_worker_core_obj)},
    {MP_ROM_QSTR(MP_QSTR_media_info), MP_ROM_PTR(&py_display_media_info_obj)},
};
static MP_DEFINE_CONST_DICT(py_display_locals_dict, py_display_locals_dict_table);

MP_DEFINE_CONST_OBJ_TYPE(
    esp_vision_display_type,
    MP_QSTR_ESP32Display,
    MP_TYPE_FLAG_NONE,
    make_new, py_display_make_new,
    locals_dict, &py_display_locals_dict
);

static const mp_rom_map_elem_t display_module_globals_table[] = {
    {MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_display)},
    {MP_ROM_QSTR(MP_QSTR_Display), MP_ROM_PTR(&esp_vision_display_type)},
    {MP_ROM_QSTR(MP_QSTR_ESP32Display), MP_ROM_PTR(&esp_vision_display_type)},
};
static MP_DEFINE_CONST_DICT(display_module_globals, display_module_globals_table);

const mp_obj_module_t mp_module_display = {
    .base = {&mp_type_module},
    .globals = (mp_obj_dict_t *) &display_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_display, mp_module_display);
