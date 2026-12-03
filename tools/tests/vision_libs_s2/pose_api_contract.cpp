/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "esp_vision_libs/task/pose.h"
#include "postprocess.hpp"
extern "C" {
#include "host_port.h"
}
#include <cassert>
#include <cstdio>

class PoseBackend final : public evl_model_backend {
public:
    unsigned runs = 0;
    esp_vision_libs_status_t initialize(esp_vision_libs_model_t) override
    {
        return ESP_VISION_LIBS_OK;
    }
    esp_vision_libs_status_t run(esp_vision_libs_execution_mode_t) override
    {
        ++runs;
        return ESP_VISION_LIBS_OK;
    }
};
static evl_candidate candidate{};
static bool bad_points;
static unsigned point_calls;
esp_vision_libs_status_t evl_candidates(esp_vision_libs_model_t model, float, float, size_t, evl_candidate **out, size_t *count)
{
    assert(model->task_family == ESP_VISION_LIBS_POSE);
    *out = &candidate; *count = 1; return ESP_VISION_LIBS_OK;
}
esp_vision_libs_detection_t evl_detection(const evl_candidate &, const esp_vision_libs_image_view_t *)
{
    esp_vision_libs_detection_t result{}; result.class_id = 3; return result;
}
esp_vision_libs_status_t evl_pose_points(esp_vision_libs_model_t, const evl_candidate &, const esp_vision_libs_image_view_t *, float, esp_vision_libs_keypoint_t *out)
{
    ++point_calls;
    if (bad_points) {
        return ESP_VISION_LIBS_BACKEND_ERROR;
    }
    for (unsigned i = 0; i < 17; ++i) out[i] = {float(i), 0, 1, true};
    return ESP_VISION_LIBS_OK;
}
int main()
{
    test_port_reset();
    esp_vision_libs_context_config_t limits{};
    limits.persistent_internal_limit = limits.total_peak_internal_limit = 65536;
    esp_vision_libs_context_t context = nullptr;
    assert(esp_vision_libs_context_create(&limits, &context) == ESP_VISION_LIBS_OK);
    esp_vision_libs_model model{}; PoseBackend backend;
    model.context = context; model.backend = &backend; model.info.backend = ESP_VISION_LIBS_ESPDL;
    model.info.can_run_image = true; model.info.input_count = 1; model.info.output_count = 9;
    int32_t input_shape[] = {1, 2, 2, 1}, exponent = 0; int8_t input_data[4] {};
    evl_tensor input{}; input.info.dtype = ESP_VISION_LIBS_I8; input.info.rank = 4;
    input.info.dimensions = input_shape; input.info.size_bytes = sizeof(input_data); input.data = input_data;
    input.info.quantization.kind = ESP_VISION_LIBS_QUANT_POWER_OF_TWO; input.info.quantization.count = 1;
    input.info.quantization.exponents = &exponent; model.inputs = &input;
    evl_tensor ports[9] {}; model.outputs = ports;
    const char *names[] = {"score0", "box0", "kpt0", "score1", "box1", "kpt1", "score2", "box2", "kpt2"};
    int32_t dims[9][4];
    for (int i = 0; i < 9; ++i) {
        dims[i][0] = 1; dims[i][1] = dims[i][2] = 2; dims[i][3] = i % 3 == 0 ? 1 : i % 3 == 1 ? 64 : 51;
        auto &t = ports[i].info; t.name = names[i]; t.rank = 4; t.dimensions = dims[i];
        t.dtype = ESP_VISION_LIBS_I8; t.size_bytes = size_t(4 * dims[i][3]);
        t.quantization.kind = ESP_VISION_LIBS_QUANT_POWER_OF_TWO; t.quantization.count = 1; t.quantization.exponents = &exponent;
    }
    esp_vision_libs_pose_task_config_t config{}; config.profile = ESP_VISION_LIBS_POSE_COCO17; config.max_results = 1;
    config.preprocess.std[0] = config.preprocess.std[1] = config.preprocess.std[2] = 1;
    esp_vision_libs_pose_validation_info_t info{99};
    assert(esp_vision_libs_pose_task_validate(&model, &config, &info) == ESP_VISION_LIBS_OK && info.keypoints_per_pose == 17);
    dims[2][3] = 50; info.keypoints_per_pose = 99;
    assert(esp_vision_libs_pose_task_validate(&model, &config, &info) == ESP_VISION_LIBS_MODEL_ERROR && info.keypoints_per_pose == 99);
    dims[2][3] = 51;
    esp_vision_libs_pose_config_t options{0.5f, 0.5f, 0.5f, 1};
    const uint8_t pixels[] = {1, 2, 3, 4};
    const esp_vision_libs_image_view_t image{pixels, sizeof(pixels), 2, 2, 2, ESP_VISION_LIBS_GRAY8};
    esp_vision_libs_pose_t poses[1] {}; esp_vision_libs_keypoint_t keypoints[17] {};
    esp_vision_libs_pose_buffer_t out{poses, 1, 77, 88}; esp_vision_libs_keypoint_buffer_t points{keypoints, 16, 77, 88};
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_pose_task_run(&model, &image, &config, &options, &out, &points) == ESP_VISION_LIBS_BUSY);
    assert(out.count == 77 && points.required_count == 88); evl_context_leave(context);
    bad_points = true;
    assert(esp_vision_libs_pose_task_run(&model, &image, &config, &options, &out, &points) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    assert(out.count == 0 && out.required_count == 1 && points.count == 0 && points.required_count == 17 && point_calls == 0);
    points.capacity = 17; bad_points = false;
    assert(esp_vision_libs_pose_task_run(&model, &image, &config, &options, &out, &points) == ESP_VISION_LIBS_OK);
    assert(out.count == 1 && points.count == 17 && poses[0].keypoints.offset == 0 && poses[0].keypoints.count == 17 && keypoints[16].x == 16);
    bad_points = true; poses[0].detection.class_id = 44; keypoints[0].x = 44;
    assert(esp_vision_libs_pose_task_run(&model, &image, &config, &options, &out, &points) == ESP_VISION_LIBS_BACKEND_ERROR);
    assert(!out.count && !out.required_count && !points.count && !points.required_count && poses[0].detection.class_id == 44 && keypoints[0].x == 44);
    assert(model.failed && model.task_family == ESP_VISION_LIBS_RAW && model.preprocess.std[0] == 0);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK && test_port_blocks() == 0);
    std::puts("POSE_API_PASS");
}
