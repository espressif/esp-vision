# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.16)
get_filename_component(ESP_VISION_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(ESP_VISION_LIBS_COMPONENT_DIR "${ESP_VISION_SOURCE_ROOT}/components/esp_vision_libs" CACHE PATH "Installed Libs component")
set(ESP_VISION_LIBS_TEST_FIXTURES_DIR "${ESP_VISION_SOURCE_ROOT}/tools/tests/vision_libs_s2" CACHE PATH "Public C contract fixtures")
set(ESP_VISION_LIBS_SINE_MODEL "${ESP_VISION_SOURCE_ROOT}/models/tflite/sine/sine.tflite" CACHE FILEPATH "Pinned sine model")
set(ESP_VISION_LIBS_CLASSIFICATION_MODEL "${ESP_VISION_SOURCE_ROOT}/models/tflite/person_detect/person_detect.tflite" CACHE FILEPATH "Pinned two-class classification model")
set(EXTRA_COMPONENT_DIRS "${ESP_VISION_LIBS_COMPONENT_DIR}")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esp_vision_libs_validation)
