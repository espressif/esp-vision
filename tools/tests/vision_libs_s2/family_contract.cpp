/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "family_contract.h"
#include "esp_vision_libs/task/detection.h"
#include "esp_vision_libs/task/pose.h"
#include "esp_vision_libs/task/ocr.h"
#include "system_heap_contract.h"
#include "family_oracles.hpp"
#include "pose_oracle.hpp"
#include "dl_model_base.hpp"
#include "dl_image_preprocessor.hpp"
#include "dl_detect_espdet_postprocessor.hpp"
#include "dl_detect_pico_postprocessor.hpp"
#include "dl_detect_yolo11_postprocessor.hpp"
#include "dl_pose_yolo11_postprocessor.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#define CHECK(c) do { if (!(c)) { std::printf("S2_FAMILY_FAIL %s:%d %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
#define OK(c) do { const int64_t check_started = esp_timer_get_time(); const auto check_status = (c); if (check_status != ESP_VISION_LIBS_OK) { std::printf("S2_STATUS %s:%d status=%d\n", __FILE__, __LINE__, int(check_status)); } CHECK(check_status == ESP_VISION_LIBS_OK); s2_test_after_call(#c, check_started); } while (0)

static uint32_t hash_bytes(const void *data, size_t bytes)
{
    uint32_t hash = 2166136261U;
    const auto *p = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < bytes; ++i) {
        hash = (hash ^ p[i]) * 16777619U;
    }
    return hash;
}

static int family_outputs(const char *name, esp_vision_libs_model_t model,
                          s2_family_t family, const esp_vision_libs_preprocess_config_t &preprocess,
                          const esp_vision_libs_bytes_view_t &dictionary, const esp_vision_libs_image_view_t *image,
                          const std::vector<dl::detect::result_t> &reference, const ocr_expected &ocr,
                          const std::vector<pose_confidences> &pose_scores)
{
    if (family == S2_ESPDET || family == S2_PEDESTRIAN || family == S2_YOLO11) {
        esp_vision_libs_detection_t values[64] {};
        esp_vision_libs_detection_buffer_t output{values, 64, 0, 0};
        const esp_vision_libs_detect_config_t config{0.3f, 0.45f, 64};
        const esp_vision_libs_detector_config_t task{family == S2_ESPDET ? ESP_VISION_LIBS_DETECTOR_ESPDET :
                                                     family == S2_PEDESTRIAN ? ESP_VISION_LIBS_DETECTOR_PEDESTRIAN : ESP_VISION_LIBS_DETECTOR_YOLO11, preprocess, 64};
        OK(esp_vision_libs_detector_run(model, image, &task, &config, &output));
        CHECK(output.count <= 64 && output.required_count == output.count && output.count == reference.size());
        std::printf("S2_FAMILY_COUNT %s detections=%zu\n", name, output.count);
        for (size_t i = 0; i < output.count; ++i) {
            const auto &r = values[i];
            CHECK(std::isfinite(r.score) && r.score >= config.score_threshold && r.score <= 1);
            CHECK(r.class_id >= 0 && r.box.width > 0 && r.box.height > 0);
            const auto &expected = reference[i];
            CHECK(r.class_id == expected.category && std::fabs(r.score - std::clamp(expected.score, 0.0f, 1.0f)) <= 0.000001f);
            CHECK(r.box.x == expected.box[0] && r.box.y == expected.box[1]);
            CHECK(r.box.width == expected.box[2] - expected.box[0] + 1 && r.box.height == expected.box[3] - expected.box[1] + 1);
            std::printf("S2_DETECTION %s %zu %d %d %d %d %d %.9g\n", name, i,
                        int(r.class_id), int(r.box.x), int(r.box.y), int(r.box.width), int(r.box.height), double(r.score));
        }
        output.items = nullptr; output.capacity = 0;
        const auto status = esp_vision_libs_detector_run(model, image, &task, &config, &output);
        CHECK(status == (output.required_count ? ESP_VISION_LIBS_BUFFER_TOO_SMALL : ESP_VISION_LIBS_OK));
        CHECK(output.count == 0);
    } else if (family == S2_POSE) {
        esp_vision_libs_pose_t values[16] {};
        esp_vision_libs_keypoint_t points[16 * 17] {};
        esp_vision_libs_pose_buffer_t output{values, 16, 0, 0};
        esp_vision_libs_keypoint_buffer_t keypoints{points, 16 * 17, 0, 0};
        const esp_vision_libs_pose_config_t config{0.3f, 0.45f, 0.5f, 16};
        const esp_vision_libs_pose_task_config_t task{ESP_VISION_LIBS_POSE_COCO17, preprocess, 16};
        OK(esp_vision_libs_pose_task_run(model, image, &task, &config, &output, &keypoints));
        CHECK(output.count == reference.size() && output.count == pose_scores.size());
        std::printf("S2_FAMILY_COUNT %s poses=%zu keypoints=%zu\n", name, output.count, keypoints.count);
        for (size_t i = 0; i < output.count; ++i) {
            const auto &r = values[i];
            CHECK(r.keypoints.count == 17 && r.keypoints.offset + 17 <= keypoints.count);
            CHECK(std::isfinite(r.detection.score));
            const auto &expected = reference[i];
            CHECK(r.detection.class_id == expected.category && std::fabs(r.detection.score - expected.score) <= 0.000001f);
            CHECK(r.detection.box.x == expected.box[0] && r.detection.box.y == expected.box[1]);
            CHECK(r.detection.box.width == expected.box[2] - expected.box[0] + 1 && r.detection.box.height == expected.box[3] - expected.box[1] + 1);
            std::printf("S2_POSE %s %zu %d %d %d %d %.9g\n", name, i, int(r.detection.box.x),
                        int(r.detection.box.y), int(r.detection.box.width), int(r.detection.box.height), double(r.detection.score));
            for (size_t j = 0; j < 17; ++j) {
                const auto &p = points[r.keypoints.offset + j];
                CHECK(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.score));
                CHECK(expected.keypoint.size() == 34);
                const float raw_score = pose_scores[i][j];
                CHECK(p.valid == (raw_score >= config.keypoint_threshold));
                if (p.valid) {
                    CHECK(int(p.x) == expected.keypoint[j * 2] && int(p.y) == expected.keypoint[j * 2 + 1]);
                    CHECK(std::fabs(p.score - std::max(0.0f, std::min(1.0f, raw_score))) <= 0.000001f);
                } else {
                    CHECK(p.x == 0 && p.y == 0 && p.score == 0);
                }
                std::printf("S2_KEYPOINT %s %zu %zu %.9g %.9g %.9g %d\n", name, i, j,
                            double(p.x), double(p.y), double(p.score), int(p.valid));
            }
        }
    } else if (family == S2_OCR_DET) {
        esp_vision_libs_ocr_region_t values[64] {};
        esp_vision_libs_ocr_region_buffer_t output{values, 64, 0, 0};
        const esp_vision_libs_ocr_detect_config_t config{0.3f, 0.5f, 1.5f, 64};
        const esp_vision_libs_ocr_detector_config_t task{ESP_VISION_LIBS_OCR_DETECT_DB, preprocess, 64};
        OK(esp_vision_libs_ocr_detector_run(model, image, &task, &config, &output));
        CHECK(output.count == std::min(size_t(config.max_results), ocr.regions.size()));
        std::vector<bool> matched(ocr.regions.size());
        for (size_t i = 0; i < output.count; ++i) {
            if (i) {
                CHECK(values[i - 1].score >= values[i].score);
            }
            bool found = false;
            for (size_t j = 0; j < ocr.regions.size(); ++j) {
                const auto &expected = ocr.regions[j];
                if (!matched[j] && values[i].box.x == expected.box.x && values[i].box.y == expected.box.y &&
                        values[i].box.width == expected.box.width && values[i].box.height == expected.box.height &&
                        std::fabs(values[i].score - expected.score) <= 0.00001f) {
                    matched[j] = found = true;
                    break;
                }
            }
            CHECK(found);
        }
        std::printf("S2_FAMILY_COUNT %s regions=%zu\n", name, output.count);
        for (size_t i = 0; i < output.count; ++i) {
            CHECK(std::isfinite(values[i].score));
            std::printf("S2_REGION %s %zu %d %d %d %d %.9g\n", name, i, int(values[i].box.x),
                        int(values[i].box.y), int(values[i].box.width), int(values[i].box.height), double(values[i].score));
            for (size_t j = 0; j < 4; ++j) {
                CHECK(std::isfinite(values[i].corners[j].x) && std::isfinite(values[i].corners[j].y));
                std::printf("S2_CORNER %s %zu %zu %.9g %.9g\n", name, i, j,
                            double(values[i].corners[j].x), double(values[i].corners[j].y));
            }
        }
        auto top_one = config;
        top_one.max_results = 1;
        OK(esp_vision_libs_ocr_detector_run(model, image, &task, &top_one, &output));
        CHECK(output.count == (ocr.regions.empty() ? 0U : 1U));
        CHECK(output.required_count == output.count);
        if (output.count) {
            CHECK(std::fabs(values[0].score - ocr.regions.front().score) <= 0.00001f);
        }
        output.items = nullptr; output.capacity = 0;
        const auto capacity_status = esp_vision_libs_ocr_detector_run(model, image, &task, &top_one, &output);
        CHECK(capacity_status == (ocr.regions.empty() ? ESP_VISION_LIBS_OK : ESP_VISION_LIBS_BUFFER_TOO_SMALL));
        CHECK(output.count == 0 && output.required_count == (ocr.regions.empty() ? 0U : 1U));
    } else if (family == S2_OCR_REC) {
        uint8_t bytes[1024] {};
        esp_vision_libs_bytes_buffer_t text{bytes, sizeof(bytes), 0, 0};
        esp_vision_libs_ocr_text_t output{};
        const esp_vision_libs_ocr_recognize_config_t config{0.0f, sizeof(bytes)};
        const esp_vision_libs_ocr_recognizer_config_t task{{ESP_VISION_LIBS_OCR_RECOGNIZE_CTC, preprocess}, dictionary, sizeof(bytes)};
        OK(esp_vision_libs_ocr_recognizer_run(model, image, &task, &config, &output, &text));
        CHECK(output.text.offset <= text.size_bytes && output.text.length <= text.size_bytes - output.text.offset);
        CHECK(std::isfinite(output.score));
        CHECK(std::string(reinterpret_cast<const char *>(bytes + output.text.offset), output.text.length) == ocr.text);
        CHECK(std::fabs(output.score - ocr.score) <= 0.00001f);
        std::printf("S2_TEXT %s %.9g ", name, double(output.score));
        for (size_t i = 0; i < output.text.length; ++i) {
            std::printf("%02x", bytes[output.text.offset + i]);
        }
        std::puts("");
    }
    return 0;
}

extern "C" int vision_libs_s2_espdl_family_contract(const char *name,
                                                    const s2_family_config_t *config, const esp_vision_libs_image_view_t *image)
{
    CHECK(name && config && image && config->model.backend == ESP_VISION_LIBS_ESPDL);
    const esp_vision_libs_asset_source_t *weights = &config->model.weights;
    CHECK(weights && weights->kind == ESP_VISION_LIBS_MEMORY_BORROW);
    const uint32_t frame_hash = hash_bytes(image->data, image->size_bytes);
    const uint32_t weights_hash = hash_bytes(weights->data, weights->size_bytes);
    std::vector<std::vector<uint8_t>> inputs, reference, image_reference;
    std::vector<std::string> output_names;
    std::vector<dl::detect::result_t> detections;
    ocr_expected ocr;
    std::vector<pose_confidences> pose_scores;
    {
        /* Direct pinned ESP-DL is an independent caller. Destroy it before Libs
         * loading so a baseline graph does not inflate Libs' measured lifetime. */
        dl::Model baseline(static_cast<const char *>(weights->data), fbs::MODEL_LOCATION_IN_FLASH_RODATA,
                           0, dl::MEMORY_MANAGER_GREEDY, nullptr, false);
        CHECK(baseline.get_fbs_model() && !baseline.get_inputs().empty() && !baseline.get_outputs().empty());
        for (const auto &entry : baseline.get_inputs()) {
            auto *tensor = entry.second;
            CHECK(tensor && tensor->get_bytes() > 0 && tensor->get_element_ptr());
            inputs.emplace_back(static_cast<size_t>(tensor->get_bytes()));
            auto &values = inputs.back();
            for (size_t i = 0; i < values.size(); ++i) {
                values[i] = static_cast<uint8_t>((i * 17 + 31) & 255);
            }
            std::memcpy(tensor->get_element_ptr(), values.data(), values.size());
        }
        {
            const int64_t started = esp_timer_get_time();
            baseline.run();
            s2_test_after_call("baseline.run", started);
        }
        for (const auto &entry : baseline.get_outputs()) {
            auto *tensor = entry.second;
            CHECK(tensor && tensor->get_bytes() > 0 && tensor->get_element_ptr());
            auto *data = static_cast<const uint8_t *>(tensor->get_element_ptr());
            reference.emplace_back(data, data + tensor->get_bytes());
            output_names.emplace_back(entry.first);
        }
        if (baseline.get_inputs().size() == 1) {
            CHECK(image->format == ESP_VISION_LIBS_RGB565_LE || image->format == ESP_VISION_LIBS_GRAY8);
            const size_t bpp = image->format == ESP_VISION_LIBS_GRAY8 ? 1 : 2;
            CHECK(image->stride_bytes == image->width * bpp);
            const auto &shape = baseline.get_input()->shape;
            CHECK(shape.size() == 4 && shape[0] == 1 && (shape[3] == 1 || shape[3] == 3));
            std::unique_ptr<dl::image::ImagePreprocessor> preprocessor;
            if (shape[3] == 1) {
                preprocessor.reset(new dl::image::ImagePreprocessor(&baseline, config->preprocess.mean[0], config->preprocess.std[0]));
            } else {
                preprocessor.reset(new dl::image::ImagePreprocessor(&baseline,
                {config->preprocess.mean[0], config->preprocess.mean[1], config->preprocess.mean[2]},
                {config->preprocess.std[0], config->preprocess.std[1], config->preprocess.std[2]}, config->preprocess.rgb_swap));
            }
            if (config->preprocess.letterbox) {
                preprocessor->enable_letterbox({config->preprocess.pad.r, config->preprocess.pad.g, config->preprocess.pad.b});
            }
            dl::image::img_t frame{const_cast<void *>(image->data), static_cast<uint16_t>(image->width),
                                   static_cast<uint16_t>(image->height), bpp == 1 ? dl::image::DL_IMAGE_PIX_TYPE_GRAY : dl::image::DL_IMAGE_PIX_TYPE_RGB565LE};
            std::vector<uint16_t> recognition;
            if (config->family == S2_OCR_REC) {
                const int target_width = shape[2], target_height = shape[1];
                recognition.assign(static_cast<size_t>(target_width) * target_height, 0x8410);
                const bool rotate = image->height >= image->width * 1.5f;
                const int oriented_width = rotate ? image->height : image->width;
                const int oriented_height = rotate ? image->width : image->height;
                const float ratio = std::min(float(target_width) / oriented_width, float(target_height) / oriented_height);
                const int width = std::max(1, int(oriented_width * ratio)), height = std::max(1, int(oriented_height * ratio));
                for (int y = 0; y < height; ++y) {
                    for (int x = 0; x < width; ++x) {
                        const int ox = std::min(oriented_width - 1, int(x / ratio));
                        const int oy = std::min(oriented_height - 1, int(y / ratio));
                        const int sx = rotate ? oy : ox, sy = rotate ? int(image->height) - ox - 1 : oy;
                        const auto *row = static_cast<const uint8_t *>(image->data) + sy * image->stride_bytes;
                        uint16_t value;
                        if (bpp == 2) {
                            std::memcpy(&value, row + sx * 2, 2);
                        } else {
                            const unsigned gray = row[sx];
                            value = uint16_t((gray >> 3) << 11 | (gray >> 2) << 5 | (gray >> 3));
                        }
                        recognition[y * target_width + x] = value;
                    }
                }
                frame = {recognition.data(), static_cast<uint16_t>(target_width), static_cast<uint16_t>(target_height), dl::image::DL_IMAGE_PIX_TYPE_RGB565LE};
            }
            preprocessor->preprocess(frame);
            {
                const int64_t started = esp_timer_get_time();
                baseline.run();
                s2_test_after_call("baseline.run", started);
            }
            for (const auto &entry : baseline.get_outputs()) {
                auto *tensor = entry.second;
                auto *data = static_cast<const uint8_t *>(tensor->get_element_ptr());
                image_reference.emplace_back(data, data + tensor->get_bytes());
            }
            if (config->family == S2_OCR_DET) {
                auto *tensor = baseline.get_outputs().begin()->second;
                reference_ocr_regions(ocr, static_cast<const int8_t *>(tensor->get_element_ptr()), tensor->shape[2], tensor->shape[1],
                                      std::ldexp(1.0f, tensor->get_exponent()), *preprocessor, shape[2], shape[1], image->width, image->height);
            } else if (config->family == S2_OCR_REC) {
                auto *tensor = baseline.get_outputs().begin()->second;
                const auto *dictionary = &config->dictionary;
                CHECK(dictionary->data);
                const size_t classes = tensor->shape.back();
                reference_ocr_text(ocr, static_cast<const int8_t *>(tensor->get_element_ptr()), tensor->get_bytes() / classes,
                                   classes, std::ldexp(1.0f, tensor->get_exponent()), dictionary->data, dictionary->size_bytes);
            }
            const std::vector<dl::detect::anchor_point_stage_t> anchors = {{8, 8, 4, 4}, {16, 16, 8, 8}, {32, 32, 16, 16}};
            auto capture = [&](auto & processor) {
                processor.clear_result(); processor.postprocess();
                const auto &values = processor.get_result(image->width, image->height);
                detections.assign(values.begin(), values.end());
            };
            if (config->family == S2_ESPDET) {
                dl::detect::ESPDetPostProcessor processor(&baseline, preprocessor.get(), 0.3f, 0.45f, 64, anchors); capture(processor);
            } else if (config->family == S2_PEDESTRIAN) {
                dl::detect::PicoPostprocessor processor(&baseline, preprocessor.get(), 0.3f, 0.45f, 64, anchors); capture(processor);
            } else if (config->family == S2_YOLO11) {
                dl::detect::yolo11PostProcessor processor(&baseline, preprocessor.get(), 0.3f, 0.45f, 64, anchors); capture(processor);
            } else if (config->family == S2_POSE) {
                dl::detect::yolo11posePostProcessor processor(&baseline, preprocessor.get(), 0.3f, 0.45f, 16, anchors); capture(processor);
                CHECK(reference_pose_confidences(baseline, *preprocessor, detections, image->width, image->height, pose_scores));
                size_t below_zero = 0, above_one = 0;
                for (const auto &pose : pose_scores) {
                    for (const float confidence : pose) {
                        below_zero += confidence < 0;
                        above_one += confidence > 1;
                    }
                }
                std::printf("S2_POSE_VISIBILITY_BOUNDARIES below_zero=%zu above_one=%zu\n", below_zero, above_one);
            }
        }
    }
    CHECK(hash_bytes(weights->data, weights->size_bytes) == weights_hash);
    esp_vision_libs_context_config_t limits{};
    limits.workspace_internal_bytes = 65536;
    limits.workspace_psram_bytes = 4 * 1024 * 1024;
    limits.persistent_internal_limit = 256 * 1024;
    limits.persistent_psram_limit = 8 * 1024 * 1024;
    limits.total_peak_internal_limit = 512 * 1024;
    limits.total_peak_psram_limit = 16 * 1024 * 1024;
    esp_vision_libs_context_t context = nullptr;
    OK(esp_vision_libs_context_create(&limits, &context));
    esp_vision_libs_memory_info_t initial{};
    OK(esp_vision_libs_context_get_memory_info(context, &initial));
    esp_vision_libs_model_t model = nullptr;
    OK(esp_vision_libs_model_load(context, &config->model, &model));
    CHECK(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_BUSY);
    CHECK(hash_bytes(weights->data, weights->size_bytes) == weights_hash);
    esp_vision_libs_model_info_t info{};
    OK(esp_vision_libs_model_get_info(model, &info));
    CHECK(info.input_count == inputs.size() && info.output_count == reference.size());
    std::vector<esp_vision_libs_tensor_view_t> in;
    std::vector<esp_vision_libs_tensor_buffer_t> out;
    std::vector<std::vector<uint8_t>> actual;
    for (const auto &values : inputs) {
        in.push_back({values.data(), values.size()});
    }
    for (size_t i = 0; i < reference.size(); ++i) {
        esp_vision_libs_tensor_info_t tensor{};
        OK(esp_vision_libs_model_get_tensor_info(model, ESP_VISION_LIBS_OUTPUT, i, &tensor));
        CHECK(tensor.name && output_names[i] == tensor.name && tensor.size_bytes == reference[i].size());
        actual.emplace_back(reference[i].size());
        out.push_back({actual.back().data(), actual.back().size(), 0, 0});
    }
    for (unsigned repeat = 0; repeat < 3; ++repeat) {
        OK(esp_vision_libs_model_run(model, in.data(), in.size(), out.data(), out.size()));
        for (size_t i = 0; i < actual.size(); ++i) {
            CHECK(actual[i] == reference[i]);
            std::printf("S2_RAW_PARITY %s %u %zu %zu %08lx\n", name, repeat, i, actual[i].size(),
                        static_cast<unsigned long>(hash_bytes(actual[i].data(), actual[i].size())));
        }
    }
    if (!image_reference.empty()) {
        if (config->family == S2_OCR_REC) {
            const esp_vision_libs_ocr_recognizer_raw_config_t task{ESP_VISION_LIBS_OCR_RECOGNIZE_CTC, config->preprocess};
            OK(esp_vision_libs_ocr_recognizer_run_raw(model, image, &task, out.data(), out.size()));
        } else {
            OK(esp_vision_libs_model_run_image(model, image, &config->preprocess, out.data(), out.size(), nullptr));
        }
        for (size_t i = 0; i < actual.size(); ++i) {
            CHECK(actual[i] == image_reference[i]);
            std::printf("S2_IMAGE_PARITY %s %zu %zu %08lx\n", name, i, actual[i].size(),
                        static_cast<unsigned long>(hash_bytes(actual[i].data(), actual[i].size())));
        }
    }
    esp_vision_libs_model_profile_t profile{};
    esp_vision_libs_module_profile_buffer_t module_profile{};
    CHECK(esp_vision_libs_model_get_profile(model, &profile, &module_profile) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(module_profile.count == 0 && module_profile.required_count > 0);
    std::vector<esp_vision_libs_module_profile_t> modules(module_profile.required_count);
    module_profile.items = modules.data(); module_profile.capacity = modules.size();
    OK(esp_vision_libs_model_get_profile(model, &profile, &module_profile));
    CHECK(module_profile.count == modules.size() && profile.latency_valid);
    for (const auto &module : modules) {
        CHECK(module.name && module.type);
    }
    CHECK(family_outputs(name, model, config->family, config->preprocess, config->dictionary, image, detections, ocr, pose_scores) == 0);
    CHECK(hash_bytes(image->data, image->size_bytes) == frame_hash);
    esp_vision_libs_memory_info_t loaded{};
    OK(esp_vision_libs_context_get_memory_info(context, &loaded));
    CHECK(!loaded.accounting_complete);
    std::printf("S2_FAMILY_MEMORY %s internal=%zu psram=%zu peak_internal=%zu peak_psram=%zu\n",
                name, loaded.owned_internal_current, loaded.owned_psram_current,
                loaded.owned_internal_peak, loaded.owned_psram_peak);
    CHECK(hash_bytes(weights->data, weights->size_bytes) == weights_hash);
    OK(esp_vision_libs_model_unload(&model));
    CHECK(hash_bytes(weights->data, weights->size_bytes) == weights_hash);
    esp_vision_libs_memory_info_t after{};
    OK(esp_vision_libs_context_get_memory_info(context, &after));
    CHECK(after.owned_internal_current == initial.owned_internal_current);
    CHECK(after.owned_psram_current == initial.owned_psram_current && after.borrowed_asset_bytes == 0);
    auto tiny = config->model;
    tiny.arena_limit_bytes = 1;
    esp_vision_libs_model_t failed = nullptr;
    CHECK(esp_vision_libs_model_load(context, &tiny, &failed) == ESP_VISION_LIBS_NO_MEMORY && !failed);
    s2_system_heap system_before;
    CHECK(s2_stable_system_heap(&system_before));
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        failed = nullptr;
        CHECK(esp_vision_libs_model_load(context, &tiny, &failed) == ESP_VISION_LIBS_NO_MEMORY && !failed);
        OK(esp_vision_libs_context_get_memory_info(context, &after));
        CHECK(after.owned_internal_current == initial.owned_internal_current && after.owned_psram_current == initial.owned_psram_current);
        CHECK(after.borrowed_asset_bytes == 0 && s2_check_system_heap(system_before));
    }
    std::printf("S2_SYSTEM_HEAP_FAILURE_RECOVERY %s attempts=8\n", name);
    OK(esp_vision_libs_context_destroy(&context));
    std::printf("VISION_LIBS_S2_FAMILY_PASS %s\n", name);
    return 0;
}
