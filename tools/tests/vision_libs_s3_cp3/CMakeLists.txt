# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.16)
set(COMPONENTS main)
if(VISION_S3_AB)
    list(APPEND COMPONENTS esp_vision_libs)
    set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../../components/esp_vision_libs")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(vision_libs_s3_cp3)
if(NOT IDF_TARGET STREQUAL "esp32s3")
    message(FATAL_ERROR "The CP3 admission test requires ESP32-S3")
endif()
