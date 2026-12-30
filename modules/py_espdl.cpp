/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <array>
#include <cstdlib>
#include <cstring>
#include "py_libs.h"
#include "pose_worker.h"
#include "py_libs_model.h"
#include "esp_vision_libs/task/detection.h"
#include "esp_vision_libs/task/pose.h"
#include "esp_vision_libs/task/ocr.h"
#include "esp_vision_libs/task/classification.h"
extern "C" {
#include "py/runtime.h"
#include "py/objstr.h"
#include "py_image.h"
}

typedef struct {
    mp_obj_base_t base;
    py_libs_owner_t *owner;
    esp_vision_libs_preprocess_config_t preprocess;
    int kind, topk;
    float score_thr, nms_thr;
    bool softmax;
} espdl_object_t;
typedef espdl_object_t espdl_model_obj_t;
extern const mp_obj_type_t espdl_model_type;
typedef espdl_object_t espdl_espdet_obj_t;
extern const mp_obj_type_t espdl_espdet_type;
typedef espdl_object_t espdl_pedestrian_detect_obj_t;
extern const mp_obj_type_t espdl_pedestrian_detect_type;
typedef espdl_object_t espdl_yolo11_obj_t;
extern const mp_obj_type_t espdl_yolo11_type;
typedef espdl_object_t espdl_yolo11n_pose_obj_t;
extern const mp_obj_type_t espdl_yolo11n_pose_type;
typedef espdl_object_t espdl_imagenet_cls_obj_t;
extern const mp_obj_type_t espdl_imagenet_cls_type;

#if ESP_VISION_POSE_WORKER
// Protected by the VM lock. The owner stays busy even if the worker finishes
// before the current service callback returns.
static py_libs_owner_t *pose_owner;

static void check_pose_owner(const py_libs_owner_t *owner)
{
    if (pose_owner && pose_owner == owner) {
        py_libs_check(ESP_VISION_LIBS_BUSY);
    }
}
#endif

// Keep the ESP-DL Python lifecycle contract independent of generic Libs errors.
static void espdl_ensure_active(const py_libs_owner_t *owner)
{
#if ESP_VISION_POSE_WORKER
    check_pose_owner(owner);
#endif
    if (!owner || (!owner->model && !owner->tracker)) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("Model is deinitialized"));
    }
}

static esp_vision_libs_execution_mode_t espdl_parse_execution_mode(mp_obj_t mode_obj)
{
    if (!mp_obj_is_str(mode_obj)) {
        mp_raise_TypeError(MP_ERROR_TEXT("execution mode must be a string"));
    }
    size_t length;
    const char *mode = mp_obj_str_get_data(mode_obj, &length);
    if (length == sizeof("single_core") - 1 && std::memcmp(mode, "single_core", length) == 0) {
        return ESP_VISION_LIBS_EXECUTION_SINGLE_CORE;
    }
    if (length == sizeof("auto") - 1 && std::memcmp(mode, "auto", length) == 0) {
        return ESP_VISION_LIBS_EXECUTION_AUTO;
    }
    mp_raise_ValueError(MP_ERROR_TEXT("execution mode must be 'single_core' or 'auto'"));
}

static mp_obj_t espdl_supports_execution_mode(mp_obj_t mode)
{
    return mp_obj_new_bool(esp_vision_libs_model_supports_execution_mode(
                               ESP_VISION_LIBS_ESPDL, espdl_parse_execution_mode(mode)));
}
static MP_DEFINE_CONST_FUN_OBJ_1(espdl_supports_execution_mode_obj, espdl_supports_execution_mode);

static mp_obj_t espdl_set_execution_mode(mp_obj_t self_in, mp_obj_t mode)
{
    auto *self = static_cast<espdl_object_t *>(MP_OBJ_TO_PTR(self_in));
    espdl_ensure_active(self->owner);
    py_libs_check(esp_vision_libs_model_set_execution_mode(self->owner->model, espdl_parse_execution_mode(mode)));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(espdl_set_execution_mode_obj, espdl_set_execution_mode);

static mp_obj_t espdl_get_execution_mode(mp_obj_t self_in)
{
    auto *self = static_cast<espdl_object_t *>(MP_OBJ_TO_PTR(self_in));
    espdl_ensure_active(self->owner);
    esp_vision_libs_execution_mode_t mode;
    py_libs_check(esp_vision_libs_model_get_execution_mode(self->owner->model, &mode));
    return MP_OBJ_NEW_QSTR(mode == ESP_VISION_LIBS_EXECUTION_AUTO ? MP_QSTR_auto : MP_QSTR_single_core);
}
static MP_DEFINE_CONST_FUN_OBJ_1(espdl_get_execution_mode_obj, espdl_get_execution_mode);

static float espdl_arg_get_float_or_default(mp_obj_t obj, float default_value)
{
    return (obj == MP_OBJ_NULL) ? default_value : mp_obj_get_float_to_f(obj);
}

static std::array<float, 3> espdl_arg_get_float3_or_default(
    mp_obj_t obj,
    const std::array<float, 3> &default_value)
{
    if (obj == MP_OBJ_NULL) {
        return default_value;
    }

    if (mp_obj_is_type(obj, &mp_type_tuple) || mp_obj_is_type(obj, &mp_type_list)) {
        mp_obj_t *items = nullptr;
        mp_obj_get_array_fixed_n(obj, 3, &items);
        return {
            mp_obj_get_float_to_f(items[0]),
            mp_obj_get_float_to_f(items[1]),
            mp_obj_get_float_to_f(items[2]),
        };
    }

    float value = mp_obj_get_float_to_f(obj);
    return {value, value, value};
}

static void espdl_validate_preprocess_std(const std::array<float, 3> &std_values)
{
    if ((std_values[0] <= 0.0f) || (std_values[1] <= 0.0f) || (std_values[2] <= 0.0f)) {
        mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("std values must be positive"));
    }
}

static uint8_t espdl_clamp_u8(float value)
{
    if (value <= 0.0f) {
        return 0;
    }
    if (value >= 255.0f) {
        return 255;
    }
    return (uint8_t)value;
}

static int espdl_validate_topk(mp_int_t topk)
{
    if (topk < 1 || (size_t)topk > SIZE_MAX / (17 * sizeof(esp_vision_libs_keypoint_t))) {
        mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("topk exceeds the supported result capacity"));
    }
    return (int)topk;
}

static image_t *espdl_get_image(mp_obj_t img_in)
{
    if (!mp_obj_is_type(img_in, &py_image_type)) {
        mp_raise_TypeError(MP_ERROR_TEXT("expected image.Image"));
    }

    image_t *img = (image_t *)py_image_cobj(img_in);
    if ((img == nullptr) || (img->pixels == nullptr) || (img->w <= 0) || (img->h <= 0)) {
        mp_raise_msg(&mp_type_ValueError, MP_ERROR_TEXT("invalid image"));
    }
    return img;
}

static esp_vision_libs_preprocess_config_t espdl_preprocess(const std::array<float, 3> &mean,
                                                            const std::array<float, 3> &std, bool letterbox)
{
    esp_vision_libs_preprocess_config_t config = {};
    for (size_t i = 0; i < 3; ++i) {
        config.mean[i] = mean[i];
        config.std[i] = std[i];
    }
    config.letterbox = letterbox;
    config.pad = {114, 114, 114};
    config.interpolation = ESP_VISION_LIBS_NEAREST;
    return config;
}

static esp_vision_libs_detector_config_t detector_config(const espdl_object_t *self)
{
    return {static_cast<esp_vision_libs_detector_profile_t>(self->kind), self->preprocess, size_t(self->topk)};
}
static esp_vision_libs_pose_task_config_t pose_config(const espdl_object_t *self)
{
    return {ESP_VISION_LIBS_POSE_COCO17, self->preprocess, size_t(self->topk)};
}
static esp_vision_libs_classifier_config_t classifier_config(const espdl_object_t *self)
{
    return {ESP_VISION_LIBS_CLASSIFIER_IMAGENET, self->preprocess, size_t(self->topk)};
}
static mp_obj_t espdl_deinit(mp_obj_t self_in)
{
    auto *self = (espdl_object_t *)MP_OBJ_TO_PTR(self_in);
#if ESP_VISION_POSE_WORKER
    check_pose_owner(self->owner);
#endif
    py_libs_check(py_libs_owner_close(&self->owner));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(espdl_deinit_obj, espdl_deinit);

static void validate_task(espdl_object_t *self)
{
    if (self->kind >= 1 && self->kind <= 3) {
        auto config = detector_config(self);
        py_libs_check(esp_vision_libs_detector_validate(self->owner->model, &config));
    } else if (self->kind == 4) {
        auto config = pose_config(self);
        py_libs_check(esp_vision_libs_pose_task_validate(self->owner->model, &config, nullptr));
    } else if (self->kind == 5) {
        auto config = classifier_config(self);
        py_libs_check(esp_vision_libs_classifier_validate(self->owner->model, &config, nullptr));
    } else {
        esp_vision_libs_model_info_t info;
        py_libs_check(esp_vision_libs_model_get_info(self->owner->model, &info));
        if (!info.can_run_image) {
            mp_raise_ValueError(MP_ERROR_TEXT("Expected an image input model"));
        }
    }
}

static mp_obj_t espdl_model_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *all_args)
{
    enum {
        ARG_path,
        ARG_mean,
        ARG_std,
        ARG_rgb_swap,
        ARG_letterbox,
        ARG_pad,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_path, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_mean, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_std, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_rgb_swap, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false}},
        {MP_QSTR_letterbox, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = true}},
        {MP_QSTR_pad, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
    };

    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    std::array<float, 3> mean_values = espdl_arg_get_float3_or_default(args[ARG_mean].u_obj, {0.0f, 0.0f, 0.0f});
    std::array<float, 3> std_values =
        espdl_arg_get_float3_or_default(args[ARG_std].u_obj, {255.0f, 255.0f, 255.0f});
    std::array<float, 3> pad_values = espdl_arg_get_float3_or_default(args[ARG_pad].u_obj, {114.0f, 114.0f, 114.0f});
    espdl_validate_preprocess_std(std_values);

    auto *self = mp_obj_malloc_with_finaliser(espdl_object_t, type);
    self->owner = nullptr;
    self->kind = 0;
    self->topk = 10;
    self->score_thr = 0;
    self->nms_thr = 0;
    self->softmax = false;
    self->preprocess = espdl_preprocess(mean_values, std_values, args[ARG_letterbox].u_bool);
    self->preprocess.rgb_swap = args[ARG_rgb_swap].u_bool;
    self->preprocess.pad = {espdl_clamp_u8(pad_values[0]), espdl_clamp_u8(pad_values[1]), espdl_clamp_u8(pad_values[2])};
    // Raw image inference uses a single row of preprocessing coordinates.
    // This holds 1024 bilinear coordinates on ESP32, with scalar fallback for
    // wider tensors. Task wrappers still reserve their candidate workspace.
    self->owner = py_libs_owner_new(16 * 1024);
    py_libs_owner_guard_t guard;
    py_libs_owner_guard(&guard, &self->owner);
    py_libs_owner_asset(self->owner, 0, mp_obj_str_get_str(args[ARG_path].u_obj));
    py_libs_owner_load(self->owner, ESP_VISION_LIBS_ESPDL);
    validate_task(self);
    nlr_pop_jump_callback(false);
    return MP_OBJ_FROM_PTR(self);
}

static mp_obj_t espdl_espdet_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *all_args)
{
    enum {
        ARG_path,
        ARG_score,
        ARG_nms,
        ARG_mean,
        ARG_std,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_path, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_score, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_nms, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_mean, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_std, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
    };

    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    float score_thr = espdl_arg_get_float_or_default(args[ARG_score].u_obj, 0.5f);
    float nms_thr = espdl_arg_get_float_or_default(args[ARG_nms].u_obj, 0.7f);
    std::array<float, 3> mean_values = espdl_arg_get_float3_or_default(args[ARG_mean].u_obj, {0.0f, 0.0f, 0.0f});
    std::array<float, 3> std_values =
        espdl_arg_get_float3_or_default(args[ARG_std].u_obj, {255.0f, 255.0f, 255.0f});
    espdl_validate_preprocess_std(std_values);

    auto *self = mp_obj_malloc_with_finaliser(espdl_object_t, type);
    self->owner = nullptr;
    self->kind = 1;
    self->topk = 10;
    self->score_thr = score_thr;
    self->nms_thr = nms_thr;
    self->softmax = false;
    self->preprocess = espdl_preprocess(mean_values, std_values, true);
    self->owner = py_libs_owner_new(0);
    py_libs_owner_guard_t guard;
    py_libs_owner_guard(&guard, &self->owner);
    py_libs_owner_asset(self->owner, 0, mp_obj_str_get_str(args[ARG_path].u_obj));
    py_libs_owner_load(self->owner, ESP_VISION_LIBS_ESPDL);
    const auto config = detector_config(self);
    py_libs_check(esp_vision_libs_espdet_prepare_workspace(self->owner->model, &config));
    py_libs_model_check_psram();
    nlr_pop_jump_callback(false);
    return MP_OBJ_FROM_PTR(self);
}

static mp_obj_t espdl_pedestrian_detect_make_new(
    const mp_obj_type_t *type,
    size_t n_args,
    size_t n_kw,
    const mp_obj_t *all_args)
{
    enum {
        ARG_path,
        ARG_score,
        ARG_nms,
        ARG_topk,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_path, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_score, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_nms, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_topk, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = 10}},
    };

    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    float score_thr = espdl_arg_get_float_or_default(args[ARG_score].u_obj, 0.7f);
    float nms_thr = espdl_arg_get_float_or_default(args[ARG_nms].u_obj, 0.5f);
    int topk = espdl_validate_topk(args[ARG_topk].u_int);

    std::array<float, 3> mean_values = {0, 0, 0}, std_values = {1, 1, 1};
    auto *self = mp_obj_malloc_with_finaliser(espdl_object_t, type);
    self->owner = nullptr;
    self->kind = 2;
    self->topk = topk;
    self->score_thr = score_thr;
    self->nms_thr = nms_thr;
    self->softmax = false;
    self->preprocess = espdl_preprocess(mean_values, std_values, false);
    self->owner = py_libs_owner_new(1024 * 1024);
    py_libs_owner_guard_t guard;
    py_libs_owner_guard(&guard, &self->owner);
    py_libs_owner_asset(self->owner, 0, mp_obj_str_get_str(args[ARG_path].u_obj));
    py_libs_owner_load(self->owner, ESP_VISION_LIBS_ESPDL);
    validate_task(self);
    nlr_pop_jump_callback(false);
    return MP_OBJ_FROM_PTR(self);
}

static mp_obj_t espdl_yolo11_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *all_args)
{
    enum {
        ARG_path,
        ARG_score,
        ARG_nms,
        ARG_topk,
        ARG_mean,
        ARG_std,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_path, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_score, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_nms, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_topk, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = 10}},
        {MP_QSTR_mean, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_std, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
    };

    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    float score_thr = espdl_arg_get_float_or_default(args[ARG_score].u_obj, 0.25f);
    float nms_thr = espdl_arg_get_float_or_default(args[ARG_nms].u_obj, 0.7f);
    int topk = espdl_validate_topk(args[ARG_topk].u_int);
    std::array<float, 3> mean_values = espdl_arg_get_float3_or_default(args[ARG_mean].u_obj, {0.0f, 0.0f, 0.0f});
    std::array<float, 3> std_values =
        espdl_arg_get_float3_or_default(args[ARG_std].u_obj, {255.0f, 255.0f, 255.0f});
    espdl_validate_preprocess_std(std_values);

    auto *self = mp_obj_malloc_with_finaliser(espdl_object_t, type);
    self->owner = nullptr;
    self->kind = 3;
    self->topk = topk;
    self->score_thr = score_thr;
    self->nms_thr = nms_thr;
    self->softmax = false;
    self->preprocess = espdl_preprocess(mean_values, std_values, true);
    self->owner = py_libs_owner_new(1024 * 1024);
    py_libs_owner_guard_t guard;
    py_libs_owner_guard(&guard, &self->owner);
    py_libs_owner_asset(self->owner, 0, mp_obj_str_get_str(args[ARG_path].u_obj));
    py_libs_owner_load(self->owner, ESP_VISION_LIBS_ESPDL);
    validate_task(self);
    nlr_pop_jump_callback(false);
    return MP_OBJ_FROM_PTR(self);
}

static mp_obj_t espdl_yolo11n_pose_make_new(
    const mp_obj_type_t *type,
    size_t n_args,
    size_t n_kw,
    const mp_obj_t *all_args)
{
    enum {
        ARG_path,
        ARG_score,
        ARG_nms,
        ARG_topk,
        ARG_mean,
        ARG_std,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_path, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_score, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_nms, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_topk, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = 10}},
        {MP_QSTR_mean, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_std, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
    };

    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    float score_thr = espdl_arg_get_float_or_default(args[ARG_score].u_obj, 0.25f);
    float nms_thr = espdl_arg_get_float_or_default(args[ARG_nms].u_obj, 0.7f);
    int topk = espdl_validate_topk(args[ARG_topk].u_int);
    std::array<float, 3> mean_values = espdl_arg_get_float3_or_default(args[ARG_mean].u_obj, {0.0f, 0.0f, 0.0f});
    std::array<float, 3> std_values =
        espdl_arg_get_float3_or_default(args[ARG_std].u_obj, {255.0f, 255.0f, 255.0f});
    espdl_validate_preprocess_std(std_values);

    auto *self = mp_obj_malloc_with_finaliser(espdl_object_t, type);
    self->owner = nullptr;
    self->kind = 4;
    self->topk = topk;
    self->score_thr = score_thr;
    self->nms_thr = nms_thr;
    self->softmax = false;
    self->preprocess = espdl_preprocess(mean_values, std_values, true);
    self->owner = py_libs_owner_new(1024 * 1024);
    py_libs_owner_guard_t guard;
    py_libs_owner_guard(&guard, &self->owner);
    py_libs_owner_asset(self->owner, 0, mp_obj_str_get_str(args[ARG_path].u_obj));
    py_libs_owner_load(self->owner, ESP_VISION_LIBS_ESPDL);
    validate_task(self);
    nlr_pop_jump_callback(false);
    return MP_OBJ_FROM_PTR(self);
}

static mp_obj_t espdl_imagenet_cls_make_new(
    const mp_obj_type_t *type,
    size_t n_args,
    size_t n_kw,
    const mp_obj_t *all_args)
{
    enum {
        ARG_path,
        ARG_topk,
        ARG_score,
        ARG_mean,
        ARG_std,
        ARG_softmax,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_path, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_topk, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = 5}},
        {MP_QSTR_score, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_mean, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_std, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_softmax, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = true}},
    };

    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    int topk = espdl_validate_topk(args[ARG_topk].u_int);
    float score_thr = espdl_arg_get_float_or_default(args[ARG_score].u_obj, 0.0f);
    std::array<float, 3> mean_values =
        espdl_arg_get_float3_or_default(args[ARG_mean].u_obj, {123.675f, 116.28f, 103.53f});
    std::array<float, 3> std_values =
        espdl_arg_get_float3_or_default(args[ARG_std].u_obj, {58.395f, 57.12f, 57.375f});
    espdl_validate_preprocess_std(std_values);

    auto *self = mp_obj_malloc_with_finaliser(espdl_object_t, type);
    self->owner = nullptr;
    self->kind = 5;
    self->topk = topk;
    self->score_thr = score_thr;
    self->nms_thr = 0;
    self->softmax = args[ARG_softmax].u_bool;
    self->preprocess = espdl_preprocess(mean_values, std_values, false);
    self->owner = py_libs_owner_new(1024 * 1024);
    py_libs_owner_guard_t guard;
    py_libs_owner_guard(&guard, &self->owner);
    py_libs_owner_asset(self->owner, 0, mp_obj_str_get_str(args[ARG_path].u_obj));
    py_libs_owner_load(self->owner, ESP_VISION_LIBS_ESPDL);
    validate_task(self);
    nlr_pop_jump_callback(false);
    return MP_OBJ_FROM_PTR(self);
}

static mp_obj_t tensor_dict(espdl_object_t *self, esp_vision_libs_tensor_direction_t direction,
                            const esp_vision_libs_tensor_buffer_t *data)
{
    esp_vision_libs_model_info_t info;
    py_libs_check(esp_vision_libs_model_get_info(self->owner->model, &info));
    size_t count = direction == ESP_VISION_LIBS_INPUT ? info.input_count : info.output_count;
    mp_obj_t dict = mp_obj_new_dict(count);
    // Preserve the published Python dtype numbers without importing ESP-DL types.
    const int dtype_numbers[] = {1, 3, 2, 5, 4, 6};
    for (size_t i = 0; i < count; ++i) {
        esp_vision_libs_tensor_info_t tensor;
        py_libs_check(esp_vision_libs_model_get_tensor_info(self->owner->model, direction, i, &tensor));
        auto *shape = (mp_obj_tuple_t *)MP_OBJ_TO_PTR(mp_obj_new_tuple(tensor.rank, nullptr));
        for (size_t j = 0; j < tensor.rank; ++j) {
            shape->items[j] = mp_obj_new_int(tensor.dimensions[j]);
        }
        int exponent = tensor.quantization.kind == ESP_VISION_LIBS_QUANT_POWER_OF_TWO ? tensor.quantization.exponents[0] : 0;
        mp_obj_t name = mp_obj_new_str(tensor.name, std::strlen(tensor.name));
        mp_obj_t values[5] = {name, MP_OBJ_FROM_PTR(shape), mp_obj_new_int(dtype_numbers[tensor.dtype]), mp_obj_new_int(exponent), mp_const_none};
        if (data) {
            values[4] = mp_obj_new_bytes((const byte *)data[i].data, data[i].size_bytes);
        }
        mp_obj_dict_store(dict, name, mp_obj_new_tuple(data ? 5 : 4, values));
    }
    return dict;
}
static mp_obj_t espdl_model_inputs(mp_obj_t self_in)
{
    auto *self = (espdl_object_t *)MP_OBJ_TO_PTR(self_in); espdl_ensure_active(self->owner);
    return tensor_dict(self, ESP_VISION_LIBS_INPUT, nullptr);
}
static MP_DEFINE_CONST_FUN_OBJ_1(espdl_model_inputs_obj, espdl_model_inputs);
static mp_obj_t espdl_model_outputs(mp_obj_t self_in)
{
    auto *self = (espdl_object_t *)MP_OBJ_TO_PTR(self_in); espdl_ensure_active(self->owner);
    return tensor_dict(self, ESP_VISION_LIBS_OUTPUT, nullptr);
}
static MP_DEFINE_CONST_FUN_OBJ_1(espdl_model_outputs_obj, espdl_model_outputs);
static mp_obj_t espdl_model_predict(mp_obj_t self_in, mp_obj_t image_in)
{
    auto *self = (espdl_object_t *)MP_OBJ_TO_PTR(self_in); espdl_ensure_active(self->owner);
    auto image = py_libs_image(espdl_get_image(image_in));
    esp_vision_libs_model_info_t info;
    py_libs_check(esp_vision_libs_model_get_info(self->owner->model, &info));
    auto *outputs = m_new(esp_vision_libs_tensor_buffer_t, info.output_count);
    for (size_t i = 0; i < info.output_count; ++i) {
        esp_vision_libs_tensor_info_t tensor;
        py_libs_check(esp_vision_libs_model_get_tensor_info(self->owner->model, ESP_VISION_LIBS_OUTPUT, i, &tensor));
        outputs[i] = {m_new(uint8_t, tensor.size_bytes), tensor.size_bytes, 0, 0};
    }
    py_libs_check(esp_vision_libs_model_run_image(self->owner->model, &image, &self->preprocess, outputs, info.output_count, nullptr));
    return tensor_dict(self, ESP_VISION_LIBS_OUTPUT, outputs);
}
static MP_DEFINE_CONST_FUN_OBJ_2(espdl_model_predict_obj, espdl_model_predict);

static mp_obj_t espdl_model_recognize_ctc(mp_obj_t self_in, mp_obj_t image_in, mp_obj_t charset)
{
    if (!mp_obj_is_type(self_in, &espdl_model_type)) {
        mp_raise_TypeError(MP_ERROR_TEXT("expected espdl.Model"));
    }
    auto *self = static_cast<espdl_object_t *>(MP_OBJ_TO_PTR(self_in));
    espdl_ensure_active(self->owner);
    const auto image = py_libs_image(espdl_get_image(image_in));
    mp_buffer_info_t dictionary;
    mp_get_buffer_raise(charset, &dictionary, MP_BUFFER_READ);
    auto model = self->owner->model;
    esp_vision_libs_tensor_info_t input;
    py_libs_check(esp_vision_libs_model_get_tensor_info(model, ESP_VISION_LIBS_INPUT, 0, &input));
    // The caller owns orientation and resizing, as in the PP-OCR example.
    if (input.rank != 4 || image.format != ESP_VISION_LIBS_RGB565_LE ||
            image.width != uint32_t(input.dimensions[2]) || image.height != uint32_t(input.dimensions[1]) ||
            image.height >= image.width * 1.5f) {
        mp_raise_ValueError(MP_ERROR_TEXT("expected model-sized landscape RGB565 line"));
    }
    esp_vision_libs_tensor_info_t output;
    py_libs_check(esp_vision_libs_model_get_tensor_info(model, ESP_VISION_LIBS_OUTPUT, 0, &output));
    if (!output.rank || output.dtype != ESP_VISION_LIBS_I8 || output.dimensions[output.rank - 1] <= 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("expected INT8 CTC output"));
    }
    const size_t classes = output.dimensions[output.rank - 1];
    const size_t steps = output.size_bytes / classes;
    if (!steps || steps > SIZE_MAX / 4 || dictionary.len % 4 || dictionary.len / 4 < classes) {
        mp_raise_ValueError(MP_ERROR_TEXT("invalid CTC output or charset size"));
    }
    const size_t capacity = steps * 4;
    const esp_vision_libs_ocr_recognizer_config_t config = {
        {ESP_VISION_LIBS_OCR_RECOGNIZE_CTC, self->preprocess},
        {static_cast<const uint8_t *>(dictionary.buf), dictionary.len}, capacity
    };
    py_libs_check(esp_vision_libs_ocr_recognizer_validate(model, &config));
    // PP-OCRv6 needs 40 four-byte records. Never materialize its raw logits in the VM.
    uint8_t local[256];
    auto *bytes = capacity <= sizeof(local) ? local : m_new(uint8_t, capacity);
    esp_vision_libs_bytes_buffer_t text = {bytes, capacity, 0, 0};
    esp_vision_libs_ocr_text_t result{};
    const esp_vision_libs_ocr_recognize_config_t options = {0, capacity};
    py_libs_check(esp_vision_libs_ocr_recognizer_run(model, &image, &config, &options, &result, &text));
    mp_obj_t items[2] = {mp_obj_new_str(reinterpret_cast<const char *>(bytes), text.size_bytes),
                         mp_obj_new_float(result.score)
                        };
    if (bytes != local) {
        m_del(uint8_t, bytes, capacity);
    }
    return mp_obj_new_tuple(2, items);
}
static MP_DEFINE_CONST_FUN_OBJ_3(espdl_model_recognize_ctc_obj, espdl_model_recognize_ctc);

static mp_obj_t detection_tuple(const esp_vision_libs_detection_t &value, mp_obj_t keypoints)
{
    mp_obj_t items[7] = {mp_obj_new_int(value.box.x), mp_obj_new_int(value.box.y),
                         mp_obj_new_int(value.box.width), mp_obj_new_int(value.box.height), mp_obj_new_float(value.score),
                         mp_obj_new_int(value.class_id), keypoints
                        };
    return mp_obj_new_tuple(keypoints == MP_OBJ_NULL ? 6 : 7, items);
}
static void append_poses(mp_obj_t results, const esp_vision_libs_pose_buffer_t &poses,
                         const esp_vision_libs_keypoint_buffer_t &points)
{
    for (size_t i = 0; i < poses.count; ++i) {
        mp_obj_t keypoints = mp_obj_new_list(0, nullptr);
        auto range = poses.items[i].keypoints;
        for (size_t j = 0; j < range.count; ++j) {
            auto &point = points.items[range.offset + j];
            mp_obj_t xy[2] = {mp_obj_new_int(int(point.x)), mp_obj_new_int(int(point.y))};
            mp_obj_list_append(keypoints, mp_obj_new_tuple(2, xy));
        }
        mp_obj_list_append(results, detection_tuple(poses.items[i].detection, keypoints));
    }
}

#if ESP_VISION_POSE_WORKER
static void finish_pose(void *)
{
    // Also runs during non-local exits (callback exceptions and Ctrl-C).
    // Do not enter Python again while draining the job on the VM stack.
    while (esp_vision_pose_pending()) {
        esp_vision_pose_wait_tick();
    }
    pose_owner = nullptr;
}

static mp_obj_t espdl_detect_while(mp_obj_t self_in, mp_obj_t image_in, mp_obj_t service)
{
    if (!mp_obj_is_type(self_in, &espdl_yolo11n_pose_type)) {
        mp_raise_TypeError(MP_ERROR_TEXT("expected YOLO11nPose"));
    }
    auto *self = static_cast<espdl_object_t *>(MP_OBJ_TO_PTR(self_in));
    espdl_ensure_active(self->owner);
    if (pose_owner) {
        py_libs_check(ESP_VISION_LIBS_BUSY);
    }
    if (!mp_obj_is_callable(service)) {
        mp_raise_TypeError(MP_ERROR_TEXT("expected callable service"));
    }
    auto image = py_libs_image(espdl_get_image(image_in));
    if (image.format != ESP_VISION_LIBS_RGB565_LE && image.format != ESP_VISION_LIBS_GRAY8) {
        py_libs_check(ESP_VISION_LIBS_UNSUPPORTED);
    }
    esp_vision_pose_job_t job = {
        self->owner->model, image, pose_config(self),
        {self->score_thr, self->nms_thr, 0.5f, size_t(self->topk)}, {}, {}, ESP_VISION_LIBS_BUSY
    };
    // Keep the finalisable wrapper rooted across arbitrary Python callbacks.
    volatile mp_obj_t root = self_in;
    py_libs_check(esp_vision_pose_start(&job, &self->owner->pose_storage, &self->owner->pose_capacity));
    pose_owner = self->owner;
    nlr_jump_callback_node_t cleanup;
    nlr_push_jump_callback(&cleanup, finish_pose);
    while (esp_vision_pose_pending()) {
        mp_handle_pending(MP_HANDLE_PENDING_CALLBACKS_AND_EXCEPTIONS);
        mp_call_function_0(service);
        if (esp_vision_pose_pending()) {
            esp_vision_pose_wait_tick();
        }
    }
    py_libs_check(job.status);
    mp_obj_t results = mp_obj_new_list(0, nullptr);
    append_poses(results, job.poses, job.points);
    nlr_pop_jump_callback(true);
    (void)root;
    return results;
}
static MP_DEFINE_CONST_FUN_OBJ_3(espdl_detect_while_obj, espdl_detect_while);
#endif

static mp_obj_t espdl_detect(mp_obj_t self_in, mp_obj_t image_in)
{
    auto *self = (espdl_object_t *)MP_OBJ_TO_PTR(self_in); espdl_ensure_active(self->owner);
    auto image = py_libs_image(espdl_get_image(image_in));
    mp_obj_t results = mp_obj_new_list(0, nullptr);
    if (self->kind == 4) {
        auto config = pose_config(self);
        esp_vision_libs_pose_config_t options = {self->score_thr, self->nms_thr, 0.5f, size_t(self->topk)};
        esp_vision_libs_pose_buffer_t poses = {m_new(esp_vision_libs_pose_t, self->topk), size_t(self->topk), 0, 0};
        esp_vision_libs_keypoint_buffer_t points = {m_new(esp_vision_libs_keypoint_t, self->topk * 17), size_t(self->topk) * 17, 0, 0};
        py_libs_check(esp_vision_libs_pose_task_run(self->owner->model, &image, &config, &options, &poses, &points));
        append_poses(results, poses, points);
    } else {
        auto config = detector_config(self);
        esp_vision_libs_detect_config_t options = {self->score_thr, self->nms_thr, size_t(self->topk)};
        esp_vision_libs_detection_t local[10];
        const size_t capacity = self->topk;
        auto *items = capacity <= MP_ARRAY_SIZE(local) ? local : m_new(esp_vision_libs_detection_t, capacity);
        esp_vision_libs_detection_buffer_t detections = {items, capacity, 0, 0};
        py_libs_check(esp_vision_libs_detector_run(self->owner->model, &image, &config, &options, &detections));
        for (size_t i = 0; i < detections.count; ++i) {
            mp_obj_list_append(results, detection_tuple(detections.items[i], MP_OBJ_NULL));
        }
    }
    return results;
}
static MP_DEFINE_CONST_FUN_OBJ_2(espdl_detect_obj, espdl_detect);
static mp_obj_t espdl_classify(mp_obj_t self_in, mp_obj_t image_in)
{
    auto *self = (espdl_object_t *)MP_OBJ_TO_PTR(self_in); espdl_ensure_active(self->owner);
    auto image = py_libs_image(espdl_get_image(image_in));
    auto config = classifier_config(self);
    esp_vision_libs_classifier_validation_info_t metadata;
    py_libs_check(esp_vision_libs_classifier_validate(self->owner->model, &config, &metadata));
    esp_vision_libs_classify_config_t options = {self->score_thr, size_t(self->topk), self->softmax};
    esp_vision_libs_classification_buffer_t out = {m_new(esp_vision_libs_classification_t, self->topk), size_t(self->topk), 0, 0};
    py_libs_check(esp_vision_libs_classifier_run(self->owner->model, &image, &config, &options, &out));
    mp_obj_t results = mp_obj_new_list(0, nullptr);
    for (size_t i = 0; i < out.count; ++i) {
        const auto &item = out.items[i];
        // Python historically excludes scores equal to the threshold.
        if (item.score <= self->score_thr) {
            continue;
        }
        const char *label = item.class_id >= 0 && size_t(item.class_id) < metadata.label_count ? metadata.labels[item.class_id] : "";
        mp_obj_t values[2] = {mp_obj_new_str(label, std::strlen(label)), mp_obj_new_float(item.score)};
        mp_obj_list_append(results, mp_obj_new_tuple(2, values));
    }
    return results;
}
static MP_DEFINE_CONST_FUN_OBJ_2(espdl_classify_obj, espdl_classify);

static mp_obj_t espdl_espdet_set_thresholds(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args)
{
    enum {
        ARG_self,
        ARG_score,
        ARG_nms,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_self, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_score, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_nms, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
    };

    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    espdl_espdet_obj_t *self = (espdl_espdet_obj_t *)MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    espdl_ensure_active(self->owner);

    if (args[ARG_score].u_obj != MP_OBJ_NULL) {
        self->score_thr = mp_obj_get_float_to_f(args[ARG_score].u_obj);
    }
    if (args[ARG_nms].u_obj != MP_OBJ_NULL) {
        self->nms_thr = mp_obj_get_float_to_f(args[ARG_nms].u_obj);
    }

    return args[ARG_self].u_obj;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(espdl_espdet_set_thresholds_obj, 1, espdl_espdet_set_thresholds);

static mp_obj_t espdl_pedestrian_detect_set_thresholds(
    size_t n_args,
    const mp_obj_t *pos_args,
    mp_map_t *kw_args)
{
    enum {
        ARG_self,
        ARG_score,
        ARG_nms,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_self, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_score, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_nms, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
    };

    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    espdl_pedestrian_detect_obj_t *self =
        (espdl_pedestrian_detect_obj_t *)MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    espdl_ensure_active(self->owner);

    if (args[ARG_score].u_obj != MP_OBJ_NULL) {
        self->score_thr = mp_obj_get_float_to_f(args[ARG_score].u_obj);
    }
    if (args[ARG_nms].u_obj != MP_OBJ_NULL) {
        self->nms_thr = mp_obj_get_float_to_f(args[ARG_nms].u_obj);
    }

    return args[ARG_self].u_obj;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(espdl_pedestrian_detect_set_thresholds_obj, 1, espdl_pedestrian_detect_set_thresholds);

static mp_obj_t espdl_yolo11_set_thresholds(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args)
{
    enum {
        ARG_self,
        ARG_score,
        ARG_nms,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_self, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_score, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_nms, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
    };

    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    espdl_yolo11_obj_t *self = (espdl_yolo11_obj_t *)MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    espdl_ensure_active(self->owner);

    if (args[ARG_score].u_obj != MP_OBJ_NULL) {
        self->score_thr = mp_obj_get_float_to_f(args[ARG_score].u_obj);
    }
    if (args[ARG_nms].u_obj != MP_OBJ_NULL) {
        self->nms_thr = mp_obj_get_float_to_f(args[ARG_nms].u_obj);
    }

    return args[ARG_self].u_obj;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(espdl_yolo11_set_thresholds_obj, 1, espdl_yolo11_set_thresholds);

static mp_obj_t espdl_yolo11n_pose_set_thresholds(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args)
{
    enum {
        ARG_self,
        ARG_score,
        ARG_nms,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_self, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_score, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_nms, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
    };

    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    espdl_yolo11n_pose_obj_t *self = (espdl_yolo11n_pose_obj_t *)MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    espdl_ensure_active(self->owner);

    if (args[ARG_score].u_obj != MP_OBJ_NULL) {
        self->score_thr = mp_obj_get_float_to_f(args[ARG_score].u_obj);
    }
    if (args[ARG_nms].u_obj != MP_OBJ_NULL) {
        self->nms_thr = mp_obj_get_float_to_f(args[ARG_nms].u_obj);
    }

    return args[ARG_self].u_obj;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(espdl_yolo11n_pose_set_thresholds_obj, 1, espdl_yolo11n_pose_set_thresholds);

static mp_obj_t espdl_imagenet_cls_set_thresholds(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args)
{
    enum {
        ARG_self,
        ARG_topk,
        ARG_score,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_self, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_topk, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_score, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
    };

    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    espdl_imagenet_cls_obj_t *self = (espdl_imagenet_cls_obj_t *)MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    espdl_ensure_active(self->owner);

    if (args[ARG_topk].u_obj != MP_OBJ_NULL) {
        self->topk = espdl_validate_topk(mp_obj_get_int(args[ARG_topk].u_obj));

    }
    if (args[ARG_score].u_obj != MP_OBJ_NULL) {
        self->score_thr = mp_obj_get_float_to_f(args[ARG_score].u_obj);
    }

    return args[ARG_self].u_obj;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(espdl_imagenet_cls_set_thresholds_obj, 1, espdl_imagenet_cls_set_thresholds);

static const mp_rom_map_elem_t espdl_model_locals_dict_table[] = {
    {MP_ROM_QSTR(MP_QSTR___del__), MP_ROM_PTR(&espdl_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_deinit), MP_ROM_PTR(&espdl_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_get_execution_mode), MP_ROM_PTR(&espdl_get_execution_mode_obj)},
    {MP_ROM_QSTR(MP_QSTR_set_execution_mode), MP_ROM_PTR(&espdl_set_execution_mode_obj)},
    {MP_ROM_QSTR(MP_QSTR_inputs), MP_ROM_PTR(&espdl_model_inputs_obj)},
    {MP_ROM_QSTR(MP_QSTR_outputs), MP_ROM_PTR(&espdl_model_outputs_obj)},
    {MP_ROM_QSTR(MP_QSTR_predict), MP_ROM_PTR(&espdl_model_predict_obj)},
    {MP_ROM_QSTR(MP_QSTR_recognize_ctc), MP_ROM_PTR(&espdl_model_recognize_ctc_obj)},
};
static MP_DEFINE_CONST_DICT(espdl_model_locals_dict, espdl_model_locals_dict_table);

MP_DEFINE_CONST_OBJ_TYPE(
    espdl_model_type,
    MP_QSTR_Model,
    MP_TYPE_FLAG_NONE,
    make_new, reinterpret_cast<const void *>(espdl_model_make_new),
    locals_dict, &espdl_model_locals_dict
);

static const mp_rom_map_elem_t espdl_espdet_locals_dict_table[] = {
    {MP_ROM_QSTR(MP_QSTR___del__), MP_ROM_PTR(&espdl_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_deinit), MP_ROM_PTR(&espdl_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_get_execution_mode), MP_ROM_PTR(&espdl_get_execution_mode_obj)},
    {MP_ROM_QSTR(MP_QSTR_set_execution_mode), MP_ROM_PTR(&espdl_set_execution_mode_obj)},
    {MP_ROM_QSTR(MP_QSTR_detect), MP_ROM_PTR(&espdl_detect_obj)},
    {MP_ROM_QSTR(MP_QSTR_set_thresholds), MP_ROM_PTR(&espdl_espdet_set_thresholds_obj)},
};
static MP_DEFINE_CONST_DICT(espdl_espdet_locals_dict, espdl_espdet_locals_dict_table);

MP_DEFINE_CONST_OBJ_TYPE(
    espdl_espdet_type,
    MP_QSTR_ESPDet,
    MP_TYPE_FLAG_NONE,
    make_new, reinterpret_cast<const void *>(espdl_espdet_make_new),
    locals_dict, &espdl_espdet_locals_dict
);

static const mp_rom_map_elem_t espdl_pedestrian_detect_locals_dict_table[] = {
    {MP_ROM_QSTR(MP_QSTR___del__), MP_ROM_PTR(&espdl_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_deinit), MP_ROM_PTR(&espdl_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_get_execution_mode), MP_ROM_PTR(&espdl_get_execution_mode_obj)},
    {MP_ROM_QSTR(MP_QSTR_set_execution_mode), MP_ROM_PTR(&espdl_set_execution_mode_obj)},
    {MP_ROM_QSTR(MP_QSTR_detect), MP_ROM_PTR(&espdl_detect_obj)},
    {MP_ROM_QSTR(MP_QSTR_set_thresholds), MP_ROM_PTR(&espdl_pedestrian_detect_set_thresholds_obj)},
};
static MP_DEFINE_CONST_DICT(espdl_pedestrian_detect_locals_dict, espdl_pedestrian_detect_locals_dict_table);

MP_DEFINE_CONST_OBJ_TYPE(
    espdl_pedestrian_detect_type,
    MP_QSTR_PedestrianDetect,
    MP_TYPE_FLAG_NONE,
    make_new, reinterpret_cast<const void *>(espdl_pedestrian_detect_make_new),
    locals_dict, &espdl_pedestrian_detect_locals_dict
);

static const mp_rom_map_elem_t espdl_yolo11_locals_dict_table[] = {
    {MP_ROM_QSTR(MP_QSTR___del__), MP_ROM_PTR(&espdl_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_deinit), MP_ROM_PTR(&espdl_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_get_execution_mode), MP_ROM_PTR(&espdl_get_execution_mode_obj)},
    {MP_ROM_QSTR(MP_QSTR_set_execution_mode), MP_ROM_PTR(&espdl_set_execution_mode_obj)},
    {MP_ROM_QSTR(MP_QSTR_detect), MP_ROM_PTR(&espdl_detect_obj)},
    {MP_ROM_QSTR(MP_QSTR_set_thresholds), MP_ROM_PTR(&espdl_yolo11_set_thresholds_obj)},
};
static MP_DEFINE_CONST_DICT(espdl_yolo11_locals_dict, espdl_yolo11_locals_dict_table);

MP_DEFINE_CONST_OBJ_TYPE(
    espdl_yolo11_type,
    MP_QSTR_YOLO11,
    MP_TYPE_FLAG_NONE,
    make_new, reinterpret_cast<const void *>(espdl_yolo11_make_new),
    locals_dict, &espdl_yolo11_locals_dict
);

static const mp_rom_map_elem_t espdl_yolo11n_pose_locals_dict_table[] = {
    {MP_ROM_QSTR(MP_QSTR___del__), MP_ROM_PTR(&espdl_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_deinit), MP_ROM_PTR(&espdl_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_get_execution_mode), MP_ROM_PTR(&espdl_get_execution_mode_obj)},
    {MP_ROM_QSTR(MP_QSTR_set_execution_mode), MP_ROM_PTR(&espdl_set_execution_mode_obj)},
    {MP_ROM_QSTR(MP_QSTR_detect), MP_ROM_PTR(&espdl_detect_obj)},
#if ESP_VISION_POSE_WORKER
    {MP_ROM_QSTR(MP_QSTR_detect_while), MP_ROM_PTR(&espdl_detect_while_obj)},
#endif
    {MP_ROM_QSTR(MP_QSTR_set_thresholds), MP_ROM_PTR(&espdl_yolo11n_pose_set_thresholds_obj)},
};
static MP_DEFINE_CONST_DICT(espdl_yolo11n_pose_locals_dict, espdl_yolo11n_pose_locals_dict_table);

MP_DEFINE_CONST_OBJ_TYPE(
    espdl_yolo11n_pose_type,
    MP_QSTR_YOLO11nPose,
    MP_TYPE_FLAG_NONE,
    make_new, reinterpret_cast<const void *>(espdl_yolo11n_pose_make_new),
    locals_dict, &espdl_yolo11n_pose_locals_dict
);

static const mp_rom_map_elem_t espdl_imagenet_cls_locals_dict_table[] = {
    {MP_ROM_QSTR(MP_QSTR___del__), MP_ROM_PTR(&espdl_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_classify), MP_ROM_PTR(&espdl_classify_obj)},
    {MP_ROM_QSTR(MP_QSTR_deinit), MP_ROM_PTR(&espdl_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_get_execution_mode), MP_ROM_PTR(&espdl_get_execution_mode_obj)},
    {MP_ROM_QSTR(MP_QSTR_set_execution_mode), MP_ROM_PTR(&espdl_set_execution_mode_obj)},
    {MP_ROM_QSTR(MP_QSTR_set_thresholds), MP_ROM_PTR(&espdl_imagenet_cls_set_thresholds_obj)},
};
static MP_DEFINE_CONST_DICT(espdl_imagenet_cls_locals_dict, espdl_imagenet_cls_locals_dict_table);

MP_DEFINE_CONST_OBJ_TYPE(
    espdl_imagenet_cls_type,
    MP_QSTR_ImageNetCls,
    MP_TYPE_FLAG_NONE,
    make_new, reinterpret_cast<const void *>(espdl_imagenet_cls_make_new),
    locals_dict, &espdl_imagenet_cls_locals_dict
);

static void espdl_print_profile(esp_vision_libs_model_t model)
{
    esp_vision_libs_model_profile_t profile;
    esp_vision_libs_module_profile_buffer_t modules = {};
    auto status = esp_vision_libs_model_get_profile(model, &profile, &modules);
    if (status == ESP_VISION_LIBS_BUFFER_TOO_SMALL) {
        modules.capacity = modules.required_count;
        modules.items = m_new(esp_vision_libs_module_profile_t, modules.capacity);
        status = esp_vision_libs_model_get_profile(model, &profile, &modules);
    }
    py_libs_check(status);
    const char *names[] = {"fbs_model", "parameter", "parameter_copy", "variable", "others", "total"};
    const esp_vision_libs_profile_memory_t values[] = {profile.fbs_model, profile.parameter, profile.parameter_copy,
                                                       profile.variable, profile.others, profile.total
                                                      };
    mp_print_str(MP_PYTHON_PRINTER, "\nESP-DL memory summary\n");
    for (size_t i = 0; i < 6; ++i) {
        mp_printf(MP_PYTHON_PRINTER, "%s internal=%u psram=%u flash=%u\n", names[i],
                  (unsigned)values[i].internal_bytes, (unsigned)values[i].psram_bytes, (unsigned)values[i].flash_bytes);
    }
    mp_print_str(MP_PYTHON_PRINTER, "\nESP-DL module summary\n");
    for (size_t i = 0; i < modules.count; ++i) {
        auto &item = modules.items[i];
        mp_printf(MP_PYTHON_PRINTER, "%s %s %uus\n", item.name, item.type, (unsigned)item.latency_us);
    }
}

static mp_obj_t espdl_load_model(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args)
{
    enum {
        ARG_path,
        ARG_profile,
    };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_path, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_profile, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false}},
    };

    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    py_libs_owner_t *owner = py_libs_owner_new(0);
    py_libs_owner_guard_t guard;
    py_libs_owner_guard(&guard, &owner);
    py_libs_owner_asset(owner, 0, mp_obj_str_get_str(args[ARG_path].u_obj));
    py_libs_owner_load(owner, ESP_VISION_LIBS_ESPDL);
    if (args[ARG_profile].u_bool) {
        espdl_print_profile(owner->model);
    }
    py_libs_check(py_libs_owner_close(&owner));
    nlr_pop_jump_callback(false);
    return mp_const_true;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(espdl_load_model_obj, 1, espdl_load_model);

typedef struct {
    mp_obj_base_t base;
    py_libs_owner_t *owner;
    mp_obj_t template_path;
    bool initialized;
} espdl_nanotrack_obj_t;

typedef struct {
    nlr_jump_callback_node_t callback;
    py_libs_owner_t *owner;
} espdl_template_guard_t;

static void espdl_nanotrack_release_template(void *opaque)
{
    auto *owner = static_cast<espdl_template_guard_t *>(opaque)->owner;
    free(owner->assets[0]);
    owner->assets[0] = nullptr;
    owner->asset_sizes[0] = 0;
}

static mp_obj_t espdl_nanotrack_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw,
                                         const mp_obj_t *all_args)
{
    enum { ARG_template, ARG_search, ARG_head };
    static const mp_arg_t allowed_args[] = {
        {MP_QSTR_template, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_search, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_head, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);
    auto *self = mp_obj_malloc_with_finaliser(espdl_nanotrack_obj_t, type);
    self->owner = nullptr;
    self->template_path = args[ARG_template].u_obj;
    self->initialized = false;
    self->owner = py_libs_owner_new(256 * 1024);
    py_libs_owner_guard_t guard;
    py_libs_owner_guard(&guard, &self->owner);
    esp_vision_libs_tracker_config_t config = {};
    config.algorithm = ESP_VISION_LIBS_TRACKER_NANOTRACK;
    config.template_model.kind = ESP_VISION_LIBS_MEMORY_BORROW;
    config.search_model = py_libs_owner_asset(self->owner, 1, mp_obj_str_get_str(args[ARG_search].u_obj));
    config.head_model = py_libs_owner_asset(self->owner, 2, mp_obj_str_get_str(args[ARG_head].u_obj));
    py_libs_model_check_psram();
    config.arena_limit_bytes = py_libs_model_arena_available();
    if (!config.arena_limit_bytes) {
        py_libs_check(ESP_VISION_LIBS_NO_MEMORY);
    }
    py_libs_check(esp_vision_libs_tracker_create(self->owner->context, &config, &self->owner->tracker));
    py_libs_model_check_psram();
    nlr_pop_jump_callback(false);
    return MP_OBJ_FROM_PTR(self);
}
static mp_obj_t espdl_nanotrack_init(mp_obj_t self_in, mp_obj_t image_in, mp_obj_t roi_in)
{
    auto *self = (espdl_nanotrack_obj_t *)MP_OBJ_TO_PTR(self_in); espdl_ensure_active(self->owner);
    auto image = py_libs_image(espdl_get_image(image_in));
    mp_obj_t *items; mp_obj_get_array_fixed_n(roi_in, 4, &items);
    esp_vision_libs_rect_t roi = {mp_obj_get_int(items[0]), mp_obj_get_int(items[1]), mp_obj_get_int(items[2]), mp_obj_get_int(items[3])};
    espdl_template_guard_t template_guard{};
    template_guard.owner = self->owner;
    nlr_push_jump_callback(&template_guard.callback, espdl_nanotrack_release_template);
    auto source = py_libs_owner_asset(self->owner, 0, mp_obj_str_get_str(self->template_path));
    py_libs_model_check_psram();
    auto status = esp_vision_libs_tracker_init_with_template_limit(self->owner->tracker, &image, &roi, &source,
                                                                   py_libs_model_arena_available());
    nlr_pop_jump_callback(true);
    py_libs_check(status);
    self->initialized = true;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_3(espdl_nanotrack_init_obj, espdl_nanotrack_init);
static mp_obj_t espdl_nanotrack_track(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args)
{
    const mp_arg_t allowed_args[] = {{MP_QSTR_threshold, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}}};
    mp_arg_val_t args[1]; mp_arg_parse_all(n_args - 2, pos_args + 2, kw_args, 1, allowed_args, args);
    auto *self = (espdl_nanotrack_obj_t *)MP_OBJ_TO_PTR(pos_args[0]); espdl_ensure_active(self->owner);
    if (!self->initialized) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("call NanoTrack.init before track"));
    }
    auto image = py_libs_image(espdl_get_image(pos_args[1]));
    esp_vision_libs_track_config_t config = {espdl_arg_get_float_or_default(args[0].u_obj, 0.5f)};
    esp_vision_libs_track_result_t out;
    py_libs_check(esp_vision_libs_tracker_update(self->owner->tracker, &image, &config, &out));
    if (!out.valid) {
        return mp_const_none;
    }
    mp_obj_t result[] = {mp_obj_new_int(out.box.x), mp_obj_new_int(out.box.y), mp_obj_new_int(out.box.width),
                         mp_obj_new_int(out.box.height), mp_obj_new_float(out.score)
                        };
    return mp_obj_new_tuple(5, result);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(espdl_nanotrack_track_obj, 2, espdl_nanotrack_track);
static mp_obj_t espdl_nanotrack_deinit(mp_obj_t self_in)
{
    auto *self = (espdl_nanotrack_obj_t *)MP_OBJ_TO_PTR(self_in);
    py_libs_check(py_libs_owner_close(&self->owner)); self->initialized = false;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(espdl_nanotrack_deinit_obj, espdl_nanotrack_deinit);
static const mp_rom_map_elem_t espdl_nanotrack_locals_table[] = {
    {MP_ROM_QSTR(MP_QSTR___del__), MP_ROM_PTR(&espdl_nanotrack_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_deinit), MP_ROM_PTR(&espdl_nanotrack_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_init), MP_ROM_PTR(&espdl_nanotrack_init_obj)},
    {MP_ROM_QSTR(MP_QSTR_track), MP_ROM_PTR(&espdl_nanotrack_track_obj)},
};
static MP_DEFINE_CONST_DICT(espdl_nanotrack_locals_dict, espdl_nanotrack_locals_table);

MP_DEFINE_CONST_OBJ_TYPE(
    espdl_nanotrack_type,
    MP_QSTR_NanoTrack,
    MP_TYPE_FLAG_NONE,
    make_new, reinterpret_cast<const void *>(espdl_nanotrack_make_new),
    locals_dict, &espdl_nanotrack_locals_dict
);

static const mp_rom_map_elem_t espdl_module_globals_table[] = {
    {MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_espdl)},
    {MP_ROM_QSTR(MP_QSTR_Model), MP_ROM_PTR(&espdl_model_type)},
    {MP_ROM_QSTR(MP_QSTR_NanoTrack), MP_ROM_PTR(&espdl_nanotrack_type)},
    {MP_ROM_QSTR(MP_QSTR_ESPDet), MP_ROM_PTR(&espdl_espdet_type)},
    {MP_ROM_QSTR(MP_QSTR_PedestrianDetect), MP_ROM_PTR(&espdl_pedestrian_detect_type)},
    {MP_ROM_QSTR(MP_QSTR_YOLO11), MP_ROM_PTR(&espdl_yolo11_type)},
    {MP_ROM_QSTR(MP_QSTR_YOLO11nPose), MP_ROM_PTR(&espdl_yolo11n_pose_type)},
    {MP_ROM_QSTR(MP_QSTR_ImageNetCls), MP_ROM_PTR(&espdl_imagenet_cls_type)},
    {MP_ROM_QSTR(MP_QSTR_supports_execution_mode), MP_ROM_PTR(&espdl_supports_execution_mode_obj)},
    {MP_ROM_QSTR(MP_QSTR_load_model), MP_ROM_PTR(&espdl_load_model_obj)},
};
static MP_DEFINE_CONST_DICT(espdl_module_globals, espdl_module_globals_table);

extern "C" const mp_obj_module_t espdl_module = {
    .base = {&mp_type_module},
    .globals = (mp_obj_dict_t *) &espdl_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_espdl, espdl_module);
