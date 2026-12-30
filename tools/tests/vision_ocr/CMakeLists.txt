# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.16)
set(COMPONENTS main)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../../components/esp_vision_libs")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(vision_ocr)

option(OCR_TRACE "Measure individual stages in single-caller OCR tests" OFF)
if(OCR_TRACE)
    include(../vision_pose/trace.cmake)
    foreach(file ocr_recognizer.cpp ocr_kernel.c)
        trace_source(__idf_esp_vision_libs SOURCES ${file} "${CMAKE_CURRENT_LIST_DIR}/trace.py")
    endforeach()
    trace_source(__idf_main SOURCES main.cpp "${CMAKE_CURRENT_LIST_DIR}/trace.py")
endif()
