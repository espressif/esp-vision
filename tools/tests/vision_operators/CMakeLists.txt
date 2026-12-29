# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.16)
set(COMPONENTS main)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../../components/esp_vision_libs")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(vision_operators)


option(OP_TRACE "Time individual operator stages in the test app" OFF)
if(OP_TRACE)
    include(../vision_pose/trace.cmake)
    get_filename_component(root "${EXTRA_COMPONENT_DIRS}" ABSOLUTE)
    trace_source(__idf_esp_vision_libs SOURCES "${root}/src/image/image_filters.c" "${CMAKE_CURRENT_LIST_DIR}/trace.py")
    foreach(file imlib/task/image_features.c zxing/barcode.cpp)
        trace_source(__idf_esp_vision_libs SOURCES "${root}/src/backends/${file}" "${CMAKE_CURRENT_LIST_DIR}/trace.py")
    endforeach()
    target_compile_definitions(__idf_main PRIVATE OP_TRACE=1)
endif()
