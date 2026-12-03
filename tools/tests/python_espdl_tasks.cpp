/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs/task/detection.h"
#include "esp_vision_libs/task/pose.h"
#include "esp_vision_libs/task/tracking.h"
#include "esp_vision_libs/task/classification.h"
#include <cassert>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

/* Only VM allocation/conversion and public task execution are stand-ins.
 * binding.inc contains the production adapter functions and object layout. */
struct Object {
    double number = 0;
    std::string text;
    std::vector<Object *> items;
};
using mp_obj_t = Object *;
struct mp_obj_base_t {};
struct py_libs_owner_t {
    esp_vision_libs_model_t model;
    esp_vision_libs_tracker_t tracker = nullptr;
};
static std::vector<std::unique_ptr<Object>> objects;
static std::vector<std::unique_ptr<esp_vision_libs_pose_t[]>> pose_arrays;
static std::vector<std::unique_ptr<esp_vision_libs_keypoint_t[]>> point_arrays;
static std::vector<std::unique_ptr<esp_vision_libs_detection_t[]>> detection_arrays;
static std::vector<std::unique_ptr<esp_vision_libs_classification_t[]>> class_arrays;
template<typename T> T *allocate(size_t n);
#define ALLOCATE(T, storage) template<> T *allocate<T>(size_t n) { storage.emplace_back(new T[n]()); return storage.back().get(); }
ALLOCATE(esp_vision_libs_pose_t, pose_arrays)
ALLOCATE(esp_vision_libs_keypoint_t, point_arrays)
ALLOCATE(esp_vision_libs_detection_t, detection_arrays)
ALLOCATE(esp_vision_libs_classification_t, class_arrays)
#define m_new(T, n) allocate<T>(n)
#define MP_ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define MP_OBJ_TO_PTR(p) (p)
#define MP_OBJ_NULL nullptr
static mp_obj_t mp_obj_new_list(size_t n, mp_obj_t *items)
{
    objects.emplace_back(new Object);
    if (n) {
        objects.back()->items.assign(items, items + n);
    }
    return objects.back().get();
}
static mp_obj_t mp_obj_new_tuple(size_t n, mp_obj_t *items)
{
    return mp_obj_new_list(n, items);
}
static mp_obj_t mp_obj_new_float(float v)
{
    auto o = mp_obj_new_list(0, nullptr);
    o->number = v;
    return o;
}
static mp_obj_t mp_obj_new_int(int v)
{
    return mp_obj_new_float(v);
}
static mp_obj_t mp_obj_new_str(const char *s, size_t n)
{
    auto o = mp_obj_new_list(0, nullptr);
    o->text.assign(s, n);
    return o;
}
static void mp_obj_list_append(mp_obj_t list, mp_obj_t value)
{
    list->items.push_back(value);
}
static void py_libs_check(esp_vision_libs_status_t s)
{
    assert(s == ESP_VISION_LIBS_OK);
}
static const int mp_type_OSError = 1;
#define MP_ERROR_TEXT(s) s
[[noreturn]] static void mp_raise_msg(const int *type, const char *)
{
    throw type;
}
using image_t = esp_vision_libs_image_view_t;
static image_t *espdl_get_image(mp_obj_t p)
{
    return reinterpret_cast<image_t *>(p);
}
static image_t py_libs_image(image_t *p)
{
    return *p;
}

extern "C" esp_vision_libs_status_t esp_vision_libs_pose_task_run(esp_vision_libs_model_t,
                                                                  const esp_vision_libs_image_view_t *, const esp_vision_libs_pose_task_config_t *config,
                                                                  const esp_vision_libs_pose_config_t *options, esp_vision_libs_pose_buffer_t *out,
                                                                  esp_vision_libs_keypoint_buffer_t *points)
{
    assert(config->profile == ESP_VISION_LIBS_POSE_COCO17 && config->max_results == 2);
    assert(options->max_results == 2 && out->capacity == 2 && points->capacity == 34);
    out->items[0] = {{{1, 2, 3, 4}, 0.75f, 0}, {0, 17}};
    out->count = 1;
    points->count = 17;
    // Controlled confidence values below, at and above the old 0.5 cutoff.
    const float confidence[] = {0.25f, 0.5f, 0.75f};
    for (size_t k = 0; k < 17; ++k) {
        const float score = confidence[k % 3];
        points->items[k] = score < options->keypoint_threshold ? esp_vision_libs_keypoint_t{} :
                           esp_vision_libs_keypoint_t{float(k + 10), float(k + 20), score, true};
    }
    return ESP_VISION_LIBS_OK;
}
extern "C" esp_vision_libs_status_t esp_vision_libs_detector_run(esp_vision_libs_model_t,
                                                                 const esp_vision_libs_image_view_t *, const esp_vision_libs_detector_config_t *,
                                                                 const esp_vision_libs_detect_config_t *, esp_vision_libs_detection_buffer_t *out)
{
    out->items[0] = {{1, 2, 3, 4}, 0.75f, 7}; out->count = 1;
    return ESP_VISION_LIBS_OK;
}
extern "C" esp_vision_libs_status_t esp_vision_libs_classifier_validate(esp_vision_libs_model_t,
                                                                        const esp_vision_libs_classifier_config_t *, esp_vision_libs_classifier_validation_info_t *info)
{
    static const char *labels[] = {"above", "equal"};
    *info = {labels, 2}; return ESP_VISION_LIBS_OK;
}
extern "C" esp_vision_libs_status_t esp_vision_libs_classifier_run(esp_vision_libs_model_t,
                                                                   const esp_vision_libs_image_view_t *, const esp_vision_libs_classifier_config_t *config,
                                                                   const esp_vision_libs_classify_config_t *options, esp_vision_libs_classification_buffer_t *out)
{
    assert(config->profile == ESP_VISION_LIBS_CLASSIFIER_IMAGENET && options->top_k == 2);
    assert(options->score_threshold == 0.5f);
    out->items[0] = {0, 0.75f}; out->items[1] = {1, 0.5f}; out->count = 2;
    return ESP_VISION_LIBS_OK;
}
#include "binding.inc"
int main()
{
    py_libs_owner_t closed{};
    for (const py_libs_owner_t *p : {
                static_cast<const py_libs_owner_t *>(nullptr), static_cast<const py_libs_owner_t *>(&closed)
            }) {
        bool raised = false;
        try {
            espdl_ensure_active(p);
        } catch (const int *type) {
            raised = type == &mp_type_OSError;
        }
        assert(raised);
    }
    int handle;
    closed.tracker = reinterpret_cast<esp_vision_libs_tracker_t>(&handle);
    espdl_ensure_active(&closed);
    py_libs_owner_t owner{reinterpret_cast<esp_vision_libs_model_t>(&handle)};
    espdl_object_t self{}; self.owner = &owner; self.kind = 4; self.topk = 2; self.score_thr = 0.5f;
    image_t image{};
    auto object = reinterpret_cast<mp_obj_t>(&self), input = reinterpret_cast<mp_obj_t>(&image);
    auto result = espdl_detect(object, input);
    assert(result->items.size() == 1 && result->items[0]->items.size() == 7);
    const auto &points = result->items[0]->items[6]->items;
    assert(points.size() == 17);
    for (size_t k = 0; k < 17; ++k) {
        assert(points[k]->items[0]->number == (k % 3 == 0 ? 0 : k + 10));
        assert(points[k]->items[1]->number == (k % 3 == 0 ? 0 : k + 20));
    }
    self.kind = 2;
    for (int limit : {
                10, 11
            }) {
        self.topk = limit;
        result = espdl_detect(object, input);
        assert(result->items[0]->items.size() == 6 && result->items[0]->items[5]->number == 7);
        assert(detection_arrays.size() == (limit == 10 ? 0u : 1u));
    }
    self.kind = 5;
    self.topk = 2;
    for (bool softmax : {
                false, true
            }) {
        self.softmax = softmax;
        result = espdl_classify(object, input);
        assert(result->items.size() == 1);
        assert(result->items[0]->items[0]->text == "above" && result->items[0]->items[1]->number == 0.75f);
    }
}
