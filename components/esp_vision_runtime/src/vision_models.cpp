/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "vision_models.h"

#include "esp_vision_libs/model/model.h"
#include "esp_vision_libs/task/classification.h"
#include "esp_vision_libs/task/detection.h"
#include "esp_vision_libs/task/ocr.h"
#include "esp_vision_libs/task/pose.h"
#include "esp_vision_libs/task/tracking.h"
#include "runtime_heap.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

namespace {

#if ESP_VISION_LIBS_HAS_INFERENCE

constexpr size_t kWorkspaceInternalBytes = 16 * 1024;
constexpr size_t kPersistentInternalLimit = 1024 * 1024;
constexpr size_t kPersistentPsramLimit = 24 * 1024 * 1024;
constexpr size_t kTotalPeakInternalLimit = 2 * 1024 * 1024;
constexpr size_t kTotalPeakPsramLimit = 28 * 1024 * 1024;
constexpr size_t kEspdlArenaLimit = 16 * 1024 * 1024;
constexpr size_t kTfliteArenaLimit = 16 * 1024 * 1024;
constexpr size_t kDetectionResults = 10;
constexpr size_t kRuntimeResultBytes = 128 * 1024;
constexpr size_t kOcrDetectionResults = kRuntimeResultBytes / sizeof(esp_vision_detection_t);
constexpr size_t kOcrDetectionModelResults = kOcrDetectionResults + 1;
constexpr size_t kClassificationResults = 1000;
constexpr size_t kTextBytes = kRuntimeResultBytes - sizeof(esp_vision_text_result_t);
constexpr size_t kMaximumTensors = 16;

constexpr size_t kWorkspaceDetectionBytes = 512 * 1024;
constexpr size_t kWorkspacePoseBytes = 1024 * 1024;
constexpr size_t kWorkspaceClassificationBytes = 32 * 1024;
constexpr size_t kWorkspaceOcrDetectionBytes = 384 * 1024;
constexpr size_t kWorkspaceOcrRecognitionBytes = 256 * 1024;
constexpr size_t kWorkspaceTrackerBytes = 256 * 1024;

struct OwnedBytes {
    uint8_t *data = nullptr;
    size_t size = 0;
};

struct Model {
    esp_vision_model_config_t config{};
    esp_vision_libs_context_t context = nullptr;
    esp_vision_libs_model_t model = nullptr;
    esp_vision_libs_tracker_t idle_tracker = nullptr;
    esp_vision_libs_model_info_t info{};
    esp_vision_libs_preprocess_config_t preprocess{};
    esp_vision_libs_detector_config_t detector{};
    esp_vision_libs_pose_task_config_t pose{};
    esp_vision_libs_classifier_config_t classifier{};
    esp_vision_libs_classifier_validation_info_t classifier_info{};
    esp_vision_libs_ocr_detector_config_t ocr_detector{};
    esp_vision_libs_ocr_recognizer_config_t ocr_recognizer{};
    OwnedBytes weights;
    OwnedBytes dictionary;
    OwnedBytes search;
    OwnedBytes head;
    void *scratch = nullptr;
    size_t scratch_bytes = 0;
};

struct TrackerState {
    esp_vision_libs_tracker_t tracker = nullptr;
    bool reusable = false;
};

struct ImageRegion {
    esp_vision_libs_image_view_t view{};
    uint32_t image_width = 0;
    uint32_t image_height = 0;
    uint32_t origin_x = 0;
    uint32_t origin_y = 0;
};

struct PoseScratch {
    esp_vision_libs_pose_t poses[kDetectionResults];
    esp_vision_libs_keypoint_t keypoints[kDetectionResults * 17];
};

static esp_vision_run_status_t map_status(esp_vision_libs_status_t status)
{
    switch (status) {
    case ESP_VISION_LIBS_OK:
        return ESP_VISION_RUN_OK;
    case ESP_VISION_LIBS_INVALID_ARGUMENT:
        return ESP_VISION_RUN_INVALID;
    case ESP_VISION_LIBS_UNSUPPORTED:
        return ESP_VISION_RUN_UNSUPPORTED;
    case ESP_VISION_LIBS_NO_MEMORY:
    case ESP_VISION_LIBS_BUFFER_TOO_SMALL:
        return ESP_VISION_RUN_NO_MEMORY;
    case ESP_VISION_LIBS_BUSY:
        return ESP_VISION_RUN_BUSY;
    case ESP_VISION_LIBS_NOT_INITIALIZED:
        return ESP_VISION_RUN_NOT_READY;
    case ESP_VISION_LIBS_IO_ERROR:
    case ESP_VISION_LIBS_MODEL_ERROR:
    case ESP_VISION_LIBS_BACKEND_ERROR:
    case ESP_VISION_LIBS_CALLBACK_ERROR:
    default:
        return ESP_VISION_RUN_FAILED;
    }
}

static void free_bytes(OwnedBytes *bytes)
{
    if (bytes->data) {
        heap_caps_free(bytes->data);
    }
    bytes->data = nullptr;
    bytes->size = 0;
}

static esp_vision_run_status_t read_file_contents(const char *path, OwnedBytes *out)
{
    FILE *file = std::fopen(path, "rb");
    if (!file) {
        return ESP_VISION_RUN_FAILED;
    }

    long length = 0;
    if (std::fseek(file, 0, SEEK_END) || (length = std::ftell(file)) <= 0 ||
            std::fseek(file, 0, SEEK_SET)) {
        std::fclose(file);
        return ESP_VISION_RUN_FAILED;
    }

    const size_t bytes = static_cast<size_t>(length);
    uint8_t *data = static_cast<uint8_t *>(
                        runtime_heap_alloc(bytes, 16, false));
    if (!data) {
        std::fclose(file);
        return ESP_VISION_RUN_NO_MEMORY;
    }

    const bool read_ok = std::fread(data, 1, bytes, file) == bytes;
    const bool close_ok = std::fclose(file) == 0;
    if (!read_ok || !close_ok) {
        heap_caps_free(data);
        return ESP_VISION_RUN_FAILED;
    }

    out->data = data;
    out->size = bytes;
    return ESP_VISION_RUN_OK;
}

static esp_vision_run_status_t read_model_file(const esp_vision_model_config_t &config,
                                               const char *path, OwnedBytes *out)
{
    if (config.io.begin) {
        const esp_vision_run_status_t admitted = config.io.begin(path, config.io.context);
        if (admitted != ESP_VISION_RUN_OK) {
            return admitted;
        }
    }

    const esp_vision_run_status_t status = read_file_contents(path, out);
    const bool finished = !config.io.finish || config.io.finish(path, config.io.context);
    return finished ? status : ESP_VISION_RUN_FAILED;
}

static bool validate_config(const esp_vision_model_config_t &config)
{
    if (static_cast<unsigned>(config.family) > ESP_VISION_MODEL_OCR_REC ||
            ((config.io.begin == nullptr) != (config.io.finish == nullptr))) {
        return false;
    }
    for (const auto &path : config.paths) {
        if (!std::memchr(path, '\0', sizeof(path))) {
            return false;
        }
    }
    if (!std::memchr(config.dictionary, '\0', sizeof(config.dictionary))) {
        return false;
    }
    for (size_t i = 0; i < 3; ++i) {
        if (!std::isfinite(config.mean[i]) || !std::isfinite(config.std[i]) || config.std[i] <= 0) {
            return false;
        }
    }
    if (config.family == ESP_VISION_MODEL_NANOTRACK) {
        return config.paths[0][0] && config.paths[1][0] && config.paths[2][0];
    }
    if (!config.paths[0][0]) {
        return false;
    }
    return config.family != ESP_VISION_MODEL_OCR_REC || config.dictionary[0];
}

static size_t workspace_size_for(esp_vision_model_family_t family)
{
    switch (family) {
    case ESP_VISION_MODEL_ESPDET:
    case ESP_VISION_MODEL_PEDESTRIAN:
    case ESP_VISION_MODEL_YOLO11:
        return kWorkspaceDetectionBytes;
    case ESP_VISION_MODEL_POSE:
        return kWorkspacePoseBytes;
    case ESP_VISION_MODEL_IMAGENET:
        return kWorkspaceClassificationBytes;
    case ESP_VISION_MODEL_OCR_DET:
        return kWorkspaceOcrDetectionBytes;
    case ESP_VISION_MODEL_OCR_REC:
        return kWorkspaceOcrRecognitionBytes;
    case ESP_VISION_MODEL_NANOTRACK:
        return kWorkspaceTrackerBytes;
    case ESP_VISION_MODEL_ESPDL:
    case ESP_VISION_MODEL_TFLITE:
    default:
        return 0;
    }
}

static esp_vision_libs_context_config_t context_config(esp_vision_model_family_t family)
{
    esp_vision_libs_context_config_t config{};
    config.workspace_internal_bytes = workspace_size_for(family) ? kWorkspaceInternalBytes : 0;
    config.workspace_psram_bytes = workspace_size_for(family);
    config.persistent_internal_limit = kPersistentInternalLimit;
    config.persistent_psram_limit = kPersistentPsramLimit;
    config.total_peak_internal_limit = kTotalPeakInternalLimit;
    config.total_peak_psram_limit = kTotalPeakPsramLimit;
    config.allow_psram_fallback_to_internal = true;
    return config;
}

// The Libs TFLite backend probes this whole arena before retaining only
// what the interpreter used. Leave room for allocator alignment, its brief
// model objects and tensor metadata. The Libs loader borrows the owned weight copy.
static size_t tflite_arena_limit(void)
{
    const auto usable = [](uint32_t caps, size_t budget) {
        size_t largest = heap_caps_get_largest_free_block(caps | MALLOC_CAP_8BIT);
        size_t reserve = std::min<size_t>(16 * 1024, largest / 8);
        return std::min(budget, largest - reserve) & ~size_t(15);
    };
    return std::max(usable(MALLOC_CAP_SPIRAM, kTfliteArenaLimit),
                    usable(MALLOC_CAP_INTERNAL, kPersistentInternalLimit));
}

static bool family_available(esp_vision_model_family_t family)
{
    if (family == ESP_VISION_MODEL_TFLITE) {
        return ESP_VISION_LIBS_HAS_TFLITE;
    }
    return ESP_VISION_LIBS_HAS_ESPDL &&
           (family != ESP_VISION_MODEL_NANOTRACK || ESP_VISION_LIBS_HAS_TRACKING);
}

static void configure_tasks(Model *model)
{
    auto &preprocess = model->preprocess;
    for (size_t i = 0; i < 3; ++i) {
        preprocess.mean[i] = model->config.mean[i];
        preprocess.std[i] = model->config.std[i];
    }
    preprocess.rgb_swap = model->config.rgb_swap;
    preprocess.letterbox = model->config.letterbox;
    preprocess.pad = {model->config.pad[0], model->config.pad[1], model->config.pad[2]};
    preprocess.interpolation = ESP_VISION_LIBS_NEAREST;
    model->detector.preprocess = preprocess;
    model->detector.max_results = kDetectionResults;
    switch (model->config.family) {
    case ESP_VISION_MODEL_ESPDET: model->detector.profile = ESP_VISION_LIBS_DETECTOR_ESPDET; break;
    case ESP_VISION_MODEL_PEDESTRIAN: model->detector.profile = ESP_VISION_LIBS_DETECTOR_PEDESTRIAN; break;
    case ESP_VISION_MODEL_YOLO11: model->detector.profile = ESP_VISION_LIBS_DETECTOR_YOLO11; break;
    default: break;
    }
    model->pose = {ESP_VISION_LIBS_POSE_COCO17, preprocess, kDetectionResults};
    model->classifier = {ESP_VISION_LIBS_CLASSIFIER_IMAGENET, preprocess, kClassificationResults};
    model->ocr_detector = {ESP_VISION_LIBS_OCR_DETECT_DB, preprocess, kOcrDetectionModelResults};
    model->ocr_recognizer.input = {ESP_VISION_LIBS_OCR_RECOGNIZE_CTC, preprocess};
    model->ocr_recognizer.dictionary = {model->dictionary.data, model->dictionary.size};
    model->ocr_recognizer.max_text_bytes = kTextBytes;
}

static esp_vision_run_status_t validate_task(Model *model)
{
    switch (model->config.family) {
#if ESP_VISION_LIBS_HAS_ESPDL
    case ESP_VISION_MODEL_ESPDET:
    case ESP_VISION_MODEL_PEDESTRIAN:
    case ESP_VISION_MODEL_YOLO11:
        return map_status(esp_vision_libs_detector_validate(model->model, &model->detector));
    case ESP_VISION_MODEL_POSE:
        return map_status(esp_vision_libs_pose_task_validate(model->model, &model->pose, nullptr));
    case ESP_VISION_MODEL_OCR_DET:
        return map_status(esp_vision_libs_ocr_detector_validate(model->model, &model->ocr_detector));
    case ESP_VISION_MODEL_OCR_REC:
        return map_status(esp_vision_libs_ocr_recognizer_validate(model->model, &model->ocr_recognizer));
#endif
    case ESP_VISION_MODEL_IMAGENET:
        return map_status(esp_vision_libs_classifier_validate(model->model, &model->classifier, &model->classifier_info));
    case ESP_VISION_MODEL_ESPDL:
    case ESP_VISION_MODEL_TFLITE:
        return ESP_VISION_RUN_OK;
    default:
        return ESP_VISION_RUN_UNSUPPORTED;
    }
}

static esp_vision_libs_asset_source_t borrowed_source(const OwnedBytes &bytes)
{
    esp_vision_libs_asset_source_t source{};
    source.kind = ESP_VISION_LIBS_MEMORY_BORROW;
    source.data = bytes.data;
    source.size_bytes = bytes.size;
    return source;
}

static esp_vision_libs_asset_source_t espdl_source(const OwnedBytes &bytes)
{
    esp_vision_libs_asset_source_t source = borrowed_source(bytes);
    // EDL1 requires an owned parameter copy in ESP-DL. Let Libs perform that
    // explicit copy; EDL2 remains borrowed for the full model lifetime.
    if (bytes.size >= 4 && std::memcmp(bytes.data, "EDL1", 4) == 0) {
        source.kind = ESP_VISION_LIBS_MEMORY_COPY;
    }
    return source;
}

static bool allocate_scratch(Model *model, size_t bytes)
{
    if (!bytes) {
        return true;
    }
    model->scratch = runtime_heap_alloc(bytes, 0, bytes >= 1024);
    if (!model->scratch) {
        return false;
    }
    model->scratch_bytes = bytes;
    return true;
}

static esp_vision_run_status_t release_model(Model *model)
{
    if (!model) {
        return ESP_VISION_RUN_OK;
    }
#if ESP_VISION_LIBS_HAS_TRACKING && ESP_VISION_LIBS_HAS_ESPDL
    if (model->idle_tracker) {
        const auto status = esp_vision_libs_tracker_destroy(&model->idle_tracker);
        if (status != ESP_VISION_LIBS_OK) {
            return map_status(status);
        }
    }
#endif
    if (model->model) {
        const auto status = esp_vision_libs_model_unload(&model->model);
        if (status != ESP_VISION_LIBS_OK) {
            return map_status(status);
        }
    }
    if (model->context) {
        const auto status = esp_vision_libs_context_destroy(&model->context);
        if (status != ESP_VISION_LIBS_OK) {
            return map_status(status);
        }
    }
    heap_caps_free(model->scratch);
    free_bytes(&model->weights);
    free_bytes(&model->dictionary);
    free_bytes(&model->search);
    free_bytes(&model->head);
    delete model;
    return ESP_VISION_RUN_OK;
}

static esp_vision_run_status_t create_context(Model *model)
{
    const esp_vision_libs_context_config_t config = context_config(model->config.family);
    return map_status(esp_vision_libs_context_create(&config, &model->context));
}

#if ESP_VISION_LIBS_HAS_TRACKING && ESP_VISION_LIBS_HAS_ESPDL

static esp_vision_run_status_t build_tracker_config(const Model *model,
                                                    esp_vision_libs_tracker_config_t *config)
{
    if (!model || !config || !model->search.data || !model->head.data) {
        return ESP_VISION_RUN_INVALID;
    }
    *config = {};
    config->algorithm = ESP_VISION_LIBS_TRACKER_NANOTRACK;
    config->template_model.kind = ESP_VISION_LIBS_FILE;
    config->template_model.path = model->config.paths[0];
    config->search_model = espdl_source(model->search);
    config->head_model = espdl_source(model->head);
    config->arena_limit_bytes = kEspdlArenaLimit;
    return ESP_VISION_RUN_OK;
}

static esp_vision_run_status_t load_tracker(Model *model)
{
    esp_vision_run_status_t status = read_model_file(model->config, model->config.paths[1], &model->search);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }
    status = read_model_file(model->config, model->config.paths[2], &model->head);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }
    status = create_context(model);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }

    esp_vision_libs_tracker_config_t config{};
    status = build_tracker_config(model, &config);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }
    return map_status(esp_vision_libs_tracker_create(model->context, &config, &model->idle_tracker));
}

#endif

static bool valid_tensor_quantization(const esp_vision_libs_tensor_info_t &info);

static esp_vision_run_status_t validate_tensor_info(esp_vision_libs_model_t model,
                                                    esp_vision_libs_tensor_direction_t direction, size_t count)
{
    if (!count || count > kMaximumTensors) {
        return ESP_VISION_RUN_UNSUPPORTED;
    }
    for (size_t i = 0; i < count; ++i) {
        esp_vision_libs_tensor_info_t info{};
        const esp_vision_libs_status_t query = esp_vision_libs_model_get_tensor_info(model, direction, i, &info);
        if (query != ESP_VISION_LIBS_OK) {
            return map_status(query);
        }
        if (!info.size_bytes || info.size_bytes > UINT32_MAX || !info.rank || info.rank > 4 ||
                !info.dimensions || !valid_tensor_quantization(info)) {
            return ESP_VISION_RUN_UNSUPPORTED;
        }
        size_t element_bytes = 0;
        switch (info.dtype) {
        case ESP_VISION_LIBS_F32: element_bytes = sizeof(float); break;
        case ESP_VISION_LIBS_I8:
        case ESP_VISION_LIBS_U8: element_bytes = sizeof(uint8_t); break;
        case ESP_VISION_LIBS_I16:
        case ESP_VISION_LIBS_U16: element_bytes = sizeof(uint16_t); break;
        case ESP_VISION_LIBS_I32: element_bytes = sizeof(int32_t); break;
        default:
            return ESP_VISION_RUN_UNSUPPORTED;
        }
        size_t element_count = 1;
        for (uint32_t d = 0; d < info.rank; ++d) {
            if (info.dimensions[d] <= 0 ||
                    static_cast<size_t>(info.dimensions[d]) > SIZE_MAX / element_count) {
                return ESP_VISION_RUN_UNSUPPORTED;
            }
            element_count *= static_cast<size_t>(info.dimensions[d]);
        }
        if (element_count > SIZE_MAX / element_bytes || element_count * element_bytes != info.size_bytes) {
            return ESP_VISION_RUN_UNSUPPORTED;
        }
    }
    return ESP_VISION_RUN_OK;
}

static size_t scratch_size_for(esp_vision_model_family_t family)
{
    switch (family) {
    case ESP_VISION_MODEL_ESPDET:
    case ESP_VISION_MODEL_PEDESTRIAN:
    case ESP_VISION_MODEL_YOLO11:
        return kDetectionResults * sizeof(esp_vision_libs_detection_t);
    case ESP_VISION_MODEL_IMAGENET:
        return kClassificationResults * sizeof(esp_vision_libs_classification_t);
    case ESP_VISION_MODEL_POSE:
        return sizeof(PoseScratch);
    case ESP_VISION_MODEL_OCR_DET:
        return kOcrDetectionModelResults * sizeof(esp_vision_libs_ocr_region_t);
    case ESP_VISION_MODEL_OCR_REC:
        return kTextBytes;
    default:
        return 0;
    }
}

static esp_vision_run_status_t load_model(const esp_vision_model_config_t &source_config,
                                          Model *model)
{
    const bool is_tflite = source_config.family == ESP_VISION_MODEL_TFLITE;
    const bool is_tracker = source_config.family == ESP_VISION_MODEL_NANOTRACK;
    if (is_tracker) {
#if ESP_VISION_LIBS_HAS_TRACKING && ESP_VISION_LIBS_HAS_ESPDL
        return load_tracker(model);
#else
        return ESP_VISION_RUN_UNSUPPORTED;
#endif
    }

    esp_vision_run_status_t status = read_model_file(source_config, source_config.paths[0], &model->weights);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }
    if (source_config.family == ESP_VISION_MODEL_OCR_REC) {
        status = read_model_file(source_config, source_config.dictionary, &model->dictionary);
        if (status != ESP_VISION_RUN_OK) {
            return status;
        }
    }
    status = create_context(model);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }

    configure_tasks(model);
    esp_vision_libs_model_config_t config{};
    config.backend = is_tflite ? ESP_VISION_LIBS_TFLITE : ESP_VISION_LIBS_ESPDL;
    config.weights = is_tflite ? borrowed_source(model->weights) : espdl_source(model->weights);
    config.arena_limit_bytes = is_tflite ? tflite_arena_limit() : kEspdlArenaLimit;
    if (!config.arena_limit_bytes) {
        return ESP_VISION_RUN_NO_MEMORY;
    }
    auto loaded = esp_vision_libs_model_load(model->context, &config, &model->model);
    // A competing allocator can consume some of the observed block before
    // admission. Failed Libs loads leave the handle empty and release their
    // temporary allocations. Retry at most once at a smaller size.
    if (is_tflite && loaded == ESP_VISION_LIBS_NO_MEMORY && config.arena_limit_bytes >= 8192) {
        config.arena_limit_bytes = std::min(tflite_arena_limit(), config.arena_limit_bytes / 2) & ~size_t(15);
        if (config.arena_limit_bytes) {
            loaded = esp_vision_libs_model_load(model->context, &config, &model->model);
        }
    }
    status = map_status(loaded);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }

    status = map_status(esp_vision_libs_model_get_info(model->model, &model->info));
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }
    if (model->info.backend != config.backend ||
            !model->info.input_count || !model->info.output_count ||
            model->info.input_count > kMaximumTensors || model->info.output_count > kMaximumTensors) {
        return ESP_VISION_RUN_UNSUPPORTED;
    }
    if ((source_config.family != ESP_VISION_MODEL_TFLITE && !model->info.can_run_image) ||
            (source_config.family == ESP_VISION_MODEL_ESPDL && !model->info.can_run_image)) {
        return ESP_VISION_RUN_UNSUPPORTED;
    }
    if (source_config.family == ESP_VISION_MODEL_TFLITE || source_config.family == ESP_VISION_MODEL_ESPDL) {
        status = validate_tensor_info(model->model, ESP_VISION_LIBS_OUTPUT, model->info.output_count);
        if (status != ESP_VISION_RUN_OK) {
            return status;
        }
        if (source_config.family == ESP_VISION_MODEL_TFLITE) {
            status = validate_tensor_info(model->model, ESP_VISION_LIBS_INPUT, model->info.input_count);
            if (status != ESP_VISION_RUN_OK) {
                return status;
            }
        }
    }
    status = validate_task(model);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }
    if (!allocate_scratch(model, scratch_size_for(source_config.family))) {
        return ESP_VISION_RUN_NO_MEMORY;
    }
    return ESP_VISION_RUN_OK;
}

static esp_vision_run_status_t load(const void *configuration, size_t bytes, void **instance)
{
    if (!instance) {
        return ESP_VISION_RUN_INVALID;
    }
    *instance = nullptr;
    if (!configuration || bytes != sizeof(esp_vision_model_config_t)) {
        return ESP_VISION_RUN_INVALID;
    }
    const auto &config = *static_cast<const esp_vision_model_config_t *>(configuration);
    if (!validate_config(config)) {
        return ESP_VISION_RUN_INVALID;
    }

    if (!family_available(config.family)) {
        return ESP_VISION_RUN_UNSUPPORTED;
    }
    Model *model = new (std::nothrow) Model;
    if (!model) {
        return ESP_VISION_RUN_NO_MEMORY;
    }
    *instance = model;
    model->config = config;
    return load_model(config, model);
}

static esp_vision_run_status_t unload(void **instance)
{
    if (!instance) {
        return ESP_VISION_RUN_INVALID;
    }
    const auto status = release_model(static_cast<Model *>(*instance));
    if (status == ESP_VISION_RUN_OK) {
        *instance = nullptr;
    }
    return status;
}

static esp_vision_model_contract_t contract(void *instance)
{
    const Model *model = static_cast<const Model *>(instance);
    esp_vision_model_contract_t result{};
    if (model->config.family == ESP_VISION_MODEL_TFLITE) {
        result.input_kinds = 1u << ESP_VISION_INPUT_TENSORS;
        result.result_kind = ESP_VISION_RESULT_TENSORS;
        return result;
    }
    result.input_kinds = (1u << ESP_VISION_INPUT_RGB565) | (1u << ESP_VISION_INPUT_GRAY8);
    switch (model->config.family) {
    case ESP_VISION_MODEL_POSE:
        result.result_kind = ESP_VISION_RESULT_POSE;
        break;
    case ESP_VISION_MODEL_IMAGENET:
        result.result_kind = ESP_VISION_RESULT_CLASSIFICATION;
        break;
    case ESP_VISION_MODEL_NANOTRACK:
        result.result_kind = ESP_VISION_RESULT_TRACKING;
        break;
    case ESP_VISION_MODEL_OCR_DET:
        result.result_kind = ESP_VISION_RESULT_TEXT_REGIONS;
        break;
    case ESP_VISION_MODEL_OCR_REC:
        result.result_kind = ESP_VISION_RESULT_TEXT;
        break;
    case ESP_VISION_MODEL_ESPDL:
        result.result_kind = ESP_VISION_RESULT_TENSORS;
        break;
    default:
        result.result_kind = ESP_VISION_RESULT_DETECTIONS;
        break;
    }
    return result;
}

static size_t state_size(void *instance)
{
    return static_cast<Model *>(instance)->config.family == ESP_VISION_MODEL_NANOTRACK ?
           sizeof(TrackerState) : 0;
}

static esp_vision_libs_pixel_format_t image_format(esp_vision_input_kind_t kind)
{
    return kind == ESP_VISION_INPUT_GRAY8 ? ESP_VISION_LIBS_GRAY8 : ESP_VISION_LIBS_RGB565_LE;
}

static esp_vision_run_status_t make_image(const esp_vision_input_t *input,
                                          const esp_vision_region_t *region, ImageRegion *out)
{
    if (!input || !out || !input->data || !input->width || !input->height ||
            (input->kind != ESP_VISION_INPUT_RGB565 && input->kind != ESP_VISION_INPUT_GRAY8)) {
        return ESP_VISION_RUN_UNSUPPORTED;
    }
    if (input->width > 32767 || input->height > 32767) {
        return ESP_VISION_RUN_UNSUPPORTED;
    }
    const size_t bpp = input->kind == ESP_VISION_INPUT_RGB565 ? 2 : 1;
    if (input->width > SIZE_MAX / bpp || input->stride < input->width * bpp || !input->stride) {
        return ESP_VISION_RUN_INVALID;
    }
    const size_t full_row_bytes = size_t(input->width) * bpp;
    const size_t full_rows_after_first = input->height - 1;
    if (full_rows_after_first && input->stride > (SIZE_MAX - full_row_bytes) / full_rows_after_first) {
        return ESP_VISION_RUN_INVALID;
    }
    const size_t minimum_image_bytes = full_rows_after_first * input->stride + full_row_bytes;
    if (input->bytes < minimum_image_bytes) {
        return ESP_VISION_RUN_INVALID;
    }

    uint32_t x0 = 0, y0 = 0, x1 = input->width, y1 = input->height;
    if (region) {
        if (!std::isfinite(region->x) || !std::isfinite(region->y) ||
                !std::isfinite(region->width) || !std::isfinite(region->height) ||
                region->x < 0 || region->y < 0 || region->width <= 0 || region->height <= 0 ||
                region->x + region->width > 1.00001f || region->y + region->height > 1.00001f) {
            return ESP_VISION_RUN_INVALID;
        }
        x0 = static_cast<uint32_t>(region->x * input->width);
        y0 = static_cast<uint32_t>(region->y * input->height);
        x1 = std::min<uint32_t>(input->width,
                                static_cast<uint32_t>((region->x + region->width) * input->width));
        y1 = std::min<uint32_t>(input->height,
                                static_cast<uint32_t>((region->y + region->height) * input->height));
        if (x1 <= x0 || y1 <= y0) {
            return ESP_VISION_RUN_INVALID;
        }
    }

    const size_t row_bytes = size_t(x1 - x0) * bpp;
    const size_t row_offset = size_t(y0) * input->stride + size_t(x0) * bpp;
    const size_t rows_after_first = y1 - y0 - 1;
    if (rows_after_first && input->stride > (SIZE_MAX - row_bytes) / rows_after_first) {
        return ESP_VISION_RUN_INVALID;
    }
    const size_t view_bytes = rows_after_first * input->stride + row_bytes;
    if (row_offset > input->bytes || view_bytes > input->bytes - row_offset) {
        return ESP_VISION_RUN_INVALID;
    }

    out->image_width = input->width;
    out->image_height = input->height;
    out->origin_x = x0;
    out->origin_y = y0;
    out->view.data = static_cast<const uint8_t *>(input->data) + row_offset;
    out->view.size_bytes = view_bytes;
    out->view.width = x1 - x0;
    out->view.height = y1 - y0;
    out->view.stride_bytes = input->stride;
    out->view.format = image_format(input->kind);
    return ESP_VISION_RUN_OK;
}

static char runtime_dtype(esp_vision_libs_dtype_t dtype)
{
    switch (dtype) {
    case ESP_VISION_LIBS_F32: return 'f';
    case ESP_VISION_LIBS_I8: return 'b';
    case ESP_VISION_LIBS_U8: return 'B';
    case ESP_VISION_LIBS_I16: return 'h';
    case ESP_VISION_LIBS_U16: return 'H';
    case ESP_VISION_LIBS_I32: return 'i';
    default: return 0;
    }
}

static bool zero_point_fits_dtype(esp_vision_libs_dtype_t dtype, int32_t zero_point)
{
    switch (dtype) {
    case ESP_VISION_LIBS_I8:
        return zero_point >= INT8_MIN && zero_point <= INT8_MAX;
    case ESP_VISION_LIBS_U8:
        return zero_point >= 0 && zero_point <= UINT8_MAX;
    case ESP_VISION_LIBS_I16:
        return zero_point >= INT16_MIN && zero_point <= INT16_MAX;
    case ESP_VISION_LIBS_U16:
        return zero_point >= 0 && static_cast<uint32_t>(zero_point) <= UINT16_MAX;
    case ESP_VISION_LIBS_F32:
    case ESP_VISION_LIBS_I32:
        return true;
    default:
        return false;
    }
}

static bool valid_tensor_quantization(const esp_vision_libs_tensor_info_t &info)
{
    const auto &quantization = info.quantization;
    switch (quantization.kind) {
    case ESP_VISION_LIBS_QUANT_NONE:
        return quantization.count == 0 && quantization.axis == -1 &&
               !quantization.scales && !quantization.zero_points && !quantization.exponents;
    case ESP_VISION_LIBS_QUANT_AFFINE:
        return quantization.count == 1 && quantization.axis == -1 &&
               quantization.scales && quantization.zero_points && !quantization.exponents &&
               std::isfinite(quantization.scales[0]) && quantization.scales[0] > 0 &&
               zero_point_fits_dtype(info.dtype, quantization.zero_points[0]);
    case ESP_VISION_LIBS_QUANT_POWER_OF_TWO:
        return quantization.count == 1 && quantization.axis == -1 &&
               !quantization.scales && !quantization.zero_points && quantization.exponents &&
               info.dtype != ESP_VISION_LIBS_F32 &&
               quantization.exponents[0] >= -126 && quantization.exponents[0] <= 126;
    default:
        return false;
    }
}

static bool runtime_quantization(const esp_vision_libs_tensor_info_t &info,
                                 float *scale, int32_t *zero_point)
{
    *scale = 0;
    *zero_point = 0;
    if (!valid_tensor_quantization(info)) {
        return false;
    }
    if (info.quantization.kind == ESP_VISION_LIBS_QUANT_AFFINE) {
        *scale = info.quantization.scales[0];
        *zero_point = info.quantization.zero_points[0];
    } else if (info.quantization.kind == ESP_VISION_LIBS_QUANT_POWER_OF_TWO) {
        *scale = std::ldexp(1.0f, info.quantization.exponents[0]);
        if (!std::isfinite(*scale) || *scale <= 0) {
            return false;
        }
    }
    return true;
}

static esp_vision_run_status_t get_tensor_info(Model *model,
                                               esp_vision_libs_tensor_direction_t direction, size_t index,
                                               esp_vision_libs_tensor_info_t *out)
{
    return map_status(esp_vision_libs_model_get_tensor_info(model->model, direction, index, out));
}

static esp_vision_run_status_t fill_runtime_tensor(const esp_vision_libs_tensor_info_t &info,
                                                   uint32_t offset, esp_vision_tensor_view_t *out)
{
    if (!out || !info.size_bytes || info.size_bytes > UINT32_MAX || !info.rank || info.rank > 4) {
        return ESP_VISION_RUN_UNSUPPORTED;
    }
    const char dtype = runtime_dtype(info.dtype);
    float scale = 0;
    int32_t zero_point = 0;
    if (!dtype || !runtime_quantization(info, &scale, &zero_point)) {
        return ESP_VISION_RUN_UNSUPPORTED;
    }
    *out = {};
    out->offset = offset;
    out->bytes = static_cast<uint32_t>(info.size_bytes);
    out->rank = static_cast<uint8_t>(info.rank);
    out->dtype = static_cast<uint8_t>(dtype);
    out->scale = scale;
    out->zero_point = zero_point;
    for (uint32_t i = 0; i < info.rank; ++i) {
        out->shape[i] = info.dimensions[i];
    }
    return ESP_VISION_RUN_OK;
}

static esp_vision_run_status_t run_tensors(Model *model, const esp_vision_input_t *input,
                                           const ImageRegion *image, esp_vision_output_t *output)
{
    if (!output || !output->data || model->info.output_count > kMaximumTensors) {
        return ESP_VISION_RUN_NO_MEMORY;
    }
    if (model->config.family == ESP_VISION_MODEL_TFLITE) {
        if (!input || input->kind != ESP_VISION_INPUT_TENSORS ||
                input->tensor_count != model->info.input_count || !input->tensors) {
            return ESP_VISION_RUN_UNSUPPORTED;
        }
    } else if (!image) {
        return ESP_VISION_RUN_INVALID;
    }

    esp_vision_libs_tensor_view_t inputs[kMaximumTensors] {};
    if (model->config.family == ESP_VISION_MODEL_TFLITE) {
        for (size_t i = 0; i < input->tensor_count; ++i) {
            const auto &view = input->tensors[i];
            if (view.offset > input->bytes || view.bytes > input->bytes - view.offset) {
                return ESP_VISION_RUN_INVALID;
            }
            esp_vision_libs_tensor_info_t info{};
            esp_vision_run_status_t status = get_tensor_info(model, ESP_VISION_LIBS_INPUT, i, &info);
            if (status != ESP_VISION_RUN_OK) {
                return status;
            }
            esp_vision_tensor_view_t expected{};
            status = fill_runtime_tensor(info, view.offset, &expected);
            if (status != ESP_VISION_RUN_OK) {
                return status;
            }
            if (view.bytes != expected.bytes || view.dtype != expected.dtype ||
                    view.rank != expected.rank || view.scale != expected.scale ||
                    view.zero_point != expected.zero_point) {
                return ESP_VISION_RUN_INVALID;
            }
            for (size_t d = 0; d < view.rank; ++d) {
                if (view.shape[d] != expected.shape[d]) {
                    return ESP_VISION_RUN_INVALID;
                }
            }
            inputs[i].data = static_cast<const uint8_t *>(input->data) + view.offset;
            inputs[i].size_bytes = view.bytes;
        }
    }

    const size_t descriptor_bytes = model->info.output_count * sizeof(esp_vision_tensor_view_t);
    if (descriptor_bytes > output->capacity || descriptor_bytes > SIZE_MAX - 15) {
        return ESP_VISION_RUN_NO_MEMORY;
    }
    size_t cursor = (descriptor_bytes + 15) & ~size_t(15);
    esp_vision_libs_tensor_buffer_t buffers[kMaximumTensors] {};
    size_t offsets[kMaximumTensors] {};
    esp_vision_libs_tensor_info_t infos[kMaximumTensors] {};
    for (size_t i = 0; i < model->info.output_count; ++i) {
        esp_vision_run_status_t status = get_tensor_info(model, ESP_VISION_LIBS_OUTPUT, i, &infos[i]);
        if (status != ESP_VISION_RUN_OK) {
            return status;
        }
        if (!infos[i].size_bytes || infos[i].size_bytes > UINT32_MAX ||
                infos[i].size_bytes > SIZE_MAX - cursor || cursor > UINT32_MAX) {
            return ESP_VISION_RUN_UNSUPPORTED;
        }
        if (cursor > output->capacity || infos[i].size_bytes > output->capacity - cursor) {
            return ESP_VISION_RUN_NO_MEMORY;
        }
        offsets[i] = cursor;
        buffers[i].data = output->data + cursor;
        buffers[i].capacity_bytes = infos[i].size_bytes;
        cursor += infos[i].size_bytes;
        if (i + 1 < model->info.output_count) {
            if (cursor > SIZE_MAX - 15) {
                return ESP_VISION_RUN_UNSUPPORTED;
            }
            cursor = (cursor + 15) & ~size_t(15);
        }
    }

    esp_vision_libs_status_t libs_status;
    if (model->config.family == ESP_VISION_MODEL_TFLITE) {
        libs_status = esp_vision_libs_model_run(model->model, inputs, input->tensor_count,
                                                buffers, model->info.output_count);
    } else {
        libs_status = esp_vision_libs_model_run_image(model->model, &image->view, &model->preprocess,
                                                      buffers, model->info.output_count, nullptr);
    }
    const esp_vision_run_status_t status = map_status(libs_status);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }

    auto *descriptors = reinterpret_cast<esp_vision_tensor_view_t *>(output->data);
    size_t output_bytes = descriptor_bytes;
    for (size_t i = 0; i < model->info.output_count; ++i) {
        const esp_vision_run_status_t filled = fill_runtime_tensor(infos[i],
                                                                   static_cast<uint32_t>(offsets[i]), &descriptors[i]);
        if (filled != ESP_VISION_RUN_OK) {
            return filled;
        }
        if (buffers[i].size_bytes != descriptors[i].bytes) {
            return ESP_VISION_RUN_FAILED;
        }
        output_bytes = std::max(output_bytes, offsets[i] + buffers[i].size_bytes);
    }
    output->kind = ESP_VISION_RESULT_TENSORS;
    output->count = static_cast<uint32_t>(model->info.output_count);
    output->bytes = output_bytes;
    return ESP_VISION_RUN_OK;
}

#if ESP_VISION_LIBS_HAS_ESPDL
static esp_vision_region_t normalized_box(const ImageRegion &image,
                                          const esp_vision_libs_rect_t &box)
{
    return {
        float(image.origin_x + box.x) / image.image_width,
        float(image.origin_y + box.y) / image.image_height,
        float(box.width) / image.image_width,
        float(box.height) / image.image_height,
    };
}
#endif

static size_t result_limit(uint32_t topk, size_t fallback, size_t maximum)
{
    const size_t requested = topk ? topk : fallback;
    return std::min(requested, maximum);
}

#if ESP_VISION_LIBS_HAS_ESPDL
static esp_vision_run_status_t run_detections(Model *model, const ImageRegion &image,
                                              const esp_vision_model_parameters_t *parameters, esp_vision_output_t *output)
{
    const size_t requested = result_limit(parameters->topk, kDetectionResults, kDetectionResults);
    if (!requested) {
        return ESP_VISION_RUN_INVALID;
    }
    esp_vision_libs_detect_config_t config{};
    config.score_threshold = parameters->score;
    config.nms_threshold = parameters->nms;
    config.max_results = requested;
    esp_vision_libs_detection_buffer_t results{};
    results.items = static_cast<esp_vision_libs_detection_t *>(model->scratch);
    results.capacity = kDetectionResults;
    const esp_vision_run_status_t status = map_status(
                                               esp_vision_libs_detector_run(model->model, &image.view, &model->detector, &config, &results));
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }

    const size_t capacity = output->capacity / sizeof(esp_vision_detection_t);
    const size_t count = std::min(results.count, capacity);
    auto *dest = reinterpret_cast<esp_vision_detection_t *>(output->data);
    for (size_t i = 0; i < count; ++i) {
        const auto &source = results.items[i];
        dest[i] = {normalized_box(image, source.box), source.score, source.class_id};
    }
    output->kind = ESP_VISION_RESULT_DETECTIONS;
    output->count = static_cast<uint32_t>(count);
    output->bytes = count * sizeof(esp_vision_detection_t);
    output->truncated = results.count > count;
    return ESP_VISION_RUN_OK;
}

static esp_vision_run_status_t run_pose(Model *model, const ImageRegion &image,
                                        const esp_vision_model_parameters_t *parameters, esp_vision_output_t *output)
{
    if (parameters->topk > kDetectionResults) {
        return ESP_VISION_RUN_UNSUPPORTED;
    }
    const size_t requested = result_limit(parameters->topk, kDetectionResults, kDetectionResults);
    auto *scratch = static_cast<PoseScratch *>(model->scratch);
    esp_vision_libs_pose_config_t config{};
    config.score_threshold = parameters->score;
    config.nms_threshold = parameters->nms;
    config.keypoint_threshold = 0.25f;
    config.max_results = requested;
    esp_vision_libs_pose_buffer_t poses{};
    poses.items = scratch->poses;
    poses.capacity = kDetectionResults;
    esp_vision_libs_keypoint_buffer_t keypoints{};
    keypoints.items = scratch->keypoints;
    keypoints.capacity = kDetectionResults * 17;
    const esp_vision_run_status_t status = map_status(
                                               esp_vision_libs_pose_task_run(model->model, &image.view, &model->pose, &config, &poses, &keypoints));
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }

    const size_t capacity = output->capacity / sizeof(esp_vision_pose_result_t);
    const size_t count = std::min(poses.count, capacity);
    auto *dest = reinterpret_cast<esp_vision_pose_result_t *>(output->data);
    for (size_t i = 0; i < count; ++i) {
        const auto &source = poses.items[i];
        if (source.keypoints.offset > keypoints.count ||
                source.keypoints.count > keypoints.count - source.keypoints.offset) {
            return ESP_VISION_RUN_FAILED;
        }
        std::memset(&dest[i], 0, sizeof(dest[i]));
        dest[i].detection.region = normalized_box(image, source.detection.box);
        dest[i].detection.score = source.detection.score;
        dest[i].detection.category = source.detection.class_id;
        const size_t point_count = std::min<size_t>(17, source.keypoints.count);
        dest[i].keypoint_count = static_cast<uint32_t>(point_count);
        for (size_t k = 0; k < point_count; ++k) {
            const auto &point = keypoints.items[source.keypoints.offset + k];
            if (point.valid) {
                dest[i].keypoints[k][0] = (image.origin_x + point.x) / image.image_width;
                dest[i].keypoints[k][1] = (image.origin_y + point.y) / image.image_height;
            }
        }
    }
    output->kind = ESP_VISION_RESULT_POSE;
    output->count = static_cast<uint32_t>(count);
    output->bytes = count * sizeof(esp_vision_pose_result_t);
    output->truncated = poses.count > count;
    return ESP_VISION_RUN_OK;
}

#endif

static esp_vision_run_status_t run_classification(Model *model, const ImageRegion &image,
                                                  const esp_vision_model_parameters_t *parameters, esp_vision_output_t *output)
{
    if (parameters->topk > kClassificationResults) {
        return ESP_VISION_RUN_UNSUPPORTED;
    }
    const size_t requested = result_limit(parameters->topk, 5, kClassificationResults);
    if (!requested) {
        return ESP_VISION_RUN_INVALID;
    }
    esp_vision_libs_classify_config_t config{};
    config.score_threshold = parameters->score;
    config.top_k = requested;
    config.softmax = model->config.softmax;
    esp_vision_libs_classification_buffer_t results{};
    results.items = static_cast<esp_vision_libs_classification_t *>(model->scratch);
    results.capacity = kClassificationResults;
    const esp_vision_run_status_t status = map_status(
                                               esp_vision_libs_classifier_run(model->model, &image.view, &model->classifier, &config, &results));
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }

    const size_t capacity = output->capacity / sizeof(esp_vision_classification_result_t);
    const size_t count = std::min(results.count, capacity);
    auto *dest = reinterpret_cast<esp_vision_classification_result_t *>(output->data);
    for (size_t i = 0; i < count; ++i) {
        const int32_t class_id = results.items[i].class_id;
        const char *label = class_id >= 0 && static_cast<size_t>(class_id) < model->classifier_info.label_count &&
                            model->classifier_info.labels ? model->classifier_info.labels[class_id] : nullptr;
        if (label) {
            const int written = std::snprintf(dest[i].label, sizeof(dest[i].label), "%s", label);
            if (written < 0 || static_cast<size_t>(written) >= sizeof(dest[i].label)) {
                output->truncated = true;
            }
        } else {
            std::snprintf(dest[i].label, sizeof(dest[i].label), "%ld", static_cast<long>(class_id));
        }
        dest[i].score = results.items[i].score;
    }
    output->kind = ESP_VISION_RESULT_CLASSIFICATION;
    output->count = static_cast<uint32_t>(count);
    output->bytes = count * sizeof(esp_vision_classification_result_t);
    output->truncated |= results.count > count;
    return ESP_VISION_RUN_OK;
}

#if ESP_VISION_LIBS_HAS_ESPDL
static esp_vision_run_status_t run_ocr_detection(Model *model, const ImageRegion &image,
                                                 const esp_vision_model_parameters_t *parameters, esp_vision_output_t *output)
{
    if (parameters->topk > kOcrDetectionResults) {
        return ESP_VISION_RUN_UNSUPPORTED;
    }
    const size_t output_limit = std::min(
                                    size_t(parameters->topk ? parameters->topk : kOcrDetectionResults),
                                    output->capacity / sizeof(esp_vision_detection_t));
    const size_t requested = std::min(output_limit, kOcrDetectionResults) + 1;
    if (requested > model->ocr_detector.max_results ||
            (output->capacity && !output->data)) {
        return ESP_VISION_RUN_NO_MEMORY;
    }
    esp_vision_libs_ocr_detect_config_t config{};
    config.pixel_threshold = 0.2f;
    config.score_threshold = parameters->score;
    config.expansion = 1.4f;
    config.max_results = requested;
    esp_vision_libs_ocr_region_buffer_t results{};
    results.items = static_cast<esp_vision_libs_ocr_region_t *>(model->scratch);
    results.capacity = kOcrDetectionModelResults;
    const esp_vision_run_status_t status = map_status(
                                               esp_vision_libs_ocr_detector_run(model->model, &image.view, &model->ocr_detector, &config, &results));
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }

    const size_t count = std::min(results.count, output_limit);
    auto *dest = reinterpret_cast<esp_vision_detection_t *>(output->data);
    for (size_t i = 0; i < count; ++i) {
        dest[i] = {normalized_box(image, results.items[i].box), results.items[i].score, 0};
    }
    output->kind = ESP_VISION_RESULT_TEXT_REGIONS;
    output->count = static_cast<uint32_t>(count);
    output->bytes = count * sizeof(esp_vision_detection_t);
    output->truncated = results.count > output_limit;
    return ESP_VISION_RUN_OK;
}

static esp_vision_run_status_t run_ocr_recognition(Model *model, const ImageRegion &image,
                                                   const esp_vision_model_parameters_t *parameters, esp_vision_output_t *output)
{
    if (!output->data || output->capacity < sizeof(esp_vision_text_result_t)) {
        return ESP_VISION_RUN_NO_MEMORY;
    }
    esp_vision_libs_ocr_recognize_config_t config{};
    config.score_threshold = parameters->score;
    config.max_text_bytes = kTextBytes;
    esp_vision_libs_ocr_text_t result{};
    esp_vision_libs_bytes_buffer_t text{};
    text.data = static_cast<uint8_t *>(model->scratch);
    text.capacity_bytes = model->scratch_bytes;
    const esp_vision_run_status_t status = map_status(
                                               esp_vision_libs_ocr_recognizer_run(model->model, &image.view, &model->ocr_recognizer, &config, &result, &text));
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }
    if ((!text.data && text.size_bytes) || text.size_bytes > text.capacity_bytes ||
            result.text.offset > text.size_bytes ||
            result.text.length > text.size_bytes - result.text.offset) {
        return ESP_VISION_RUN_FAILED;
    }
    const size_t text_capacity = output->capacity - sizeof(esp_vision_text_result_t);
    size_t copied = std::min(result.text.length, text_capacity);
    // The Libs result is UTF-8. If the next byte continues a character,
    // drop its partial prefix from this result slot.
    const uint8_t *const text_start = text.data ? text.data + result.text.offset : nullptr;
    while (copied && copied < result.text.length && (text_start[copied] & 0xc0) == 0x80) {
        --copied;
    }
    auto *header = reinterpret_cast<esp_vision_text_result_t *>(output->data);
    header->score = result.score;
    header->bytes = static_cast<uint32_t>(copied);
    if (copied) {
        std::memcpy(output->data + sizeof(*header), text_start, copied);
    }
    output->kind = ESP_VISION_RESULT_TEXT;
    output->count = result.text.length ? 1 : 0;
    output->bytes = result.text.length ? sizeof(*header) + copied : 0;
    output->truncated = result.text.length > copied;
    return ESP_VISION_RUN_OK;
}

#endif

#if ESP_VISION_LIBS_HAS_TRACKING && ESP_VISION_LIBS_HAS_ESPDL
static esp_vision_run_status_t create_tracker(Model *model, TrackerState *state)
{
    if (state->tracker) {
        return ESP_VISION_RUN_OK;
    }

    if (model->idle_tracker) {
        state->tracker = model->idle_tracker;
        model->idle_tracker = nullptr;
        return ESP_VISION_RUN_OK;
    }
    esp_vision_libs_tracker_config_t config{};
    esp_vision_run_status_t status = build_tracker_config(model, &config);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }
    return map_status(esp_vision_libs_tracker_create(model->context, &config, &state->tracker));
}

static esp_vision_run_status_t reset(void *instance, void *state)
{
    auto *model = static_cast<Model *>(instance);
    auto *tracker = static_cast<TrackerState *>(state);
    if (!tracker || !tracker->tracker) {
        return ESP_VISION_RUN_OK;
    }
    if (tracker->reusable && !model->idle_tracker) {
        model->idle_tracker = tracker->tracker;
        *tracker = {};
        return ESP_VISION_RUN_OK;
    }
    tracker->reusable = false;
    return map_status(esp_vision_libs_tracker_destroy(&tracker->tracker));
}

static esp_vision_libs_rect_t pixel_roi(const esp_vision_region_t &seed,
                                        uint32_t width, uint32_t height)
{
    const int x0 = static_cast<int>(seed.x * width);
    const int y0 = static_cast<int>(seed.y * height);
    const int x1 = std::min<int>(width, static_cast<int>((seed.x + seed.width) * width));
    const int y1 = std::min<int>(height, static_cast<int>((seed.y + seed.height) * height));
    return {x0, y0, x1 - x0, y1 - y0};
}

static esp_vision_run_status_t initialize(void *instance, void *state,
                                          const esp_vision_input_t *input, const esp_vision_region_t *seed)
{
    auto *model = static_cast<Model *>(instance);
    auto *tracker = static_cast<TrackerState *>(state);
    if (!tracker || !seed) {
        return ESP_VISION_RUN_INVALID;
    }
    ImageRegion image{};
    esp_vision_run_status_t status = make_image(input, nullptr, &image);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }
    status = create_tracker(model, tracker);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }

    tracker->reusable = false;
    const esp_vision_libs_rect_t roi = pixel_roi(*seed, image.image_width, image.image_height);
    if (model->config.io.begin) {
        status = model->config.io.begin(model->config.paths[0], model->config.io.context);
        if (status != ESP_VISION_RUN_OK) {
            reset(model, tracker);
            return status;
        }
    }
    const esp_vision_run_status_t initialized = map_status(
                                                    esp_vision_libs_tracker_init(tracker->tracker, &image.view, &roi));
    const bool finished = !model->config.io.finish ||
                          model->config.io.finish(model->config.paths[0], model->config.io.context);
    if (!finished || initialized != ESP_VISION_RUN_OK) {
        reset(model, tracker);
        return finished ? initialized : ESP_VISION_RUN_FAILED;
    }
    tracker->reusable = true;
    return ESP_VISION_RUN_OK;
}

static esp_vision_run_status_t run_tracker(Model *model, TrackerState *state,
                                           const esp_vision_input_t *input, const esp_vision_model_parameters_t *parameters,
                                           esp_vision_output_t *output)
{
    if (!state || !state->tracker) {
        return ESP_VISION_RUN_NOT_READY;
    }
    if (output->capacity < sizeof(esp_vision_detection_t) || !output->data) {
        return ESP_VISION_RUN_NO_MEMORY;
    }
    ImageRegion image{};
    esp_vision_run_status_t status = make_image(input, nullptr, &image);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }
    const esp_vision_libs_track_config_t config = {parameters->score};
    esp_vision_libs_track_result_t result{};
    status = map_status(esp_vision_libs_tracker_update(state->tracker, &image.view, &config, &result));
    if (status != ESP_VISION_RUN_OK) {
        state->reusable = false;
        return status;
    }
    output->kind = ESP_VISION_RESULT_TRACKING;
    output->count = result.valid ? 1 : 0;
    output->bytes = result.valid ? sizeof(esp_vision_detection_t) : 0;
    if (result.valid) {
        auto *dest = reinterpret_cast<esp_vision_detection_t *>(output->data);
        dest->region = normalized_box(image, result.box);
        dest->score = result.score;
        dest->category = 0;
    }
    (void)model;
    return ESP_VISION_RUN_OK;
}

#else
static esp_vision_run_status_t reset(void *, void *)
{
    return ESP_VISION_RUN_OK;
}
static esp_vision_run_status_t initialize(void *, void *, const esp_vision_input_t *, const esp_vision_region_t *)
{
    return ESP_VISION_RUN_UNSUPPORTED;
}
#endif

static esp_vision_run_status_t run(void *instance, void *state,
                                   const esp_vision_input_t *input, const esp_vision_region_t *region,
                                   const esp_vision_model_parameters_t *parameters, esp_vision_output_t *output)
{
    if (!instance || !input || !parameters || !output) {
        return ESP_VISION_RUN_INVALID;
    }
    auto *model = static_cast<Model *>(instance);
    if (model->config.family == ESP_VISION_MODEL_NANOTRACK) {
#if ESP_VISION_LIBS_HAS_TRACKING && ESP_VISION_LIBS_HAS_ESPDL
        return run_tracker(model, static_cast<TrackerState *>(state), input, parameters, output);
#else
        return ESP_VISION_RUN_UNSUPPORTED;
#endif
    }
    if (model->config.family == ESP_VISION_MODEL_TFLITE) {
        return run_tensors(model, input, nullptr, output);
    }

    ImageRegion image{};
    esp_vision_run_status_t status = make_image(input, region, &image);
    if (status != ESP_VISION_RUN_OK) {
        return status;
    }
    (void)state;
    switch (model->config.family) {
#if ESP_VISION_LIBS_HAS_ESPDL
    case ESP_VISION_MODEL_ESPDET:
    case ESP_VISION_MODEL_PEDESTRIAN:
    case ESP_VISION_MODEL_YOLO11:
        if (parameters->topk > kDetectionResults) {
            return ESP_VISION_RUN_UNSUPPORTED;
        }
        return run_detections(model, image, parameters, output);
    case ESP_VISION_MODEL_POSE:
        return run_pose(model, image, parameters, output);
#endif
    case ESP_VISION_MODEL_IMAGENET:
        return run_classification(model, image, parameters, output);
#if ESP_VISION_LIBS_HAS_ESPDL
    case ESP_VISION_MODEL_OCR_DET:
        return run_ocr_detection(model, image, parameters, output);
    case ESP_VISION_MODEL_OCR_REC:
        return run_ocr_recognition(model, image, parameters, output);
#endif
    case ESP_VISION_MODEL_ESPDL:
        return run_tensors(model, input, &image, output);
    case ESP_VISION_MODEL_TFLITE:
    case ESP_VISION_MODEL_NANOTRACK:
    default:
        return ESP_VISION_RUN_UNSUPPORTED;
    }
}

#else
static esp_vision_run_status_t load(const void *, size_t, void **instance)
{
    if (instance) {
        *instance = nullptr;
    }
    return ESP_VISION_RUN_UNSUPPORTED;
}
static esp_vision_run_status_t unload(void **instance)
{
    return instance && !*instance ? ESP_VISION_RUN_OK : ESP_VISION_RUN_INVALID;
}
static size_t state_size(void *)
{
    return 0;
}
static esp_vision_run_status_t initialize(void *, void *, const esp_vision_input_t *, const esp_vision_region_t *)
{
    return ESP_VISION_RUN_UNSUPPORTED;
}
static esp_vision_run_status_t run(void *, void *, const esp_vision_input_t *, const esp_vision_region_t *,
                                   const esp_vision_model_parameters_t *, esp_vision_output_t *)
{
    return ESP_VISION_RUN_UNSUPPORTED;
}
static esp_vision_run_status_t reset(void *, void *)
{
    return ESP_VISION_RUN_OK;
}
static esp_vision_model_contract_t contract(void *)
{
    return {};
}
#endif

} // namespace

void esp_vision_model_config_init(esp_vision_model_config_t *config,
                                  esp_vision_model_family_t family)
{
    std::memset(config, 0, sizeof(*config));
    config->family = family;
    config->softmax = true;
    config->letterbox = family == ESP_VISION_MODEL_ESPDET ||
                        family == ESP_VISION_MODEL_YOLO11 ||
                        family == ESP_VISION_MODEL_POSE;
    for (size_t i = 0; i < 3; ++i) {
        config->std[i] = family == ESP_VISION_MODEL_PEDESTRIAN ? 1.0f : 255.0f;
        config->pad[i] = 114;
    }
    if (family == ESP_VISION_MODEL_OCR_DET || family == ESP_VISION_MODEL_IMAGENET) {
        const float mean[3] = {123.675f, 116.28f, 103.53f};
        const float std[3] = {58.395f, 57.12f, 57.375f};
        std::memcpy(config->mean, mean, sizeof(mean));
        std::memcpy(config->std, std, sizeof(std));
        if (family == ESP_VISION_MODEL_OCR_DET) {
            config->letterbox = config->rgb_swap = true;
            std::memset(config->pad, 127, sizeof(config->pad));
        }
    } else if (family == ESP_VISION_MODEL_OCR_REC) {
        config->rgb_swap = true;
        for (size_t i = 0; i < 3; ++i) {
            config->mean[i] = config->std[i] = 127.5f;
        }
    }
}

const esp_vision_model_operations_t *esp_vision_model_operations(void)
{
    static const esp_vision_model_operations_t operations = {
        load, unload, state_size, initialize, run, reset, contract
    };
    return &operations;
}
