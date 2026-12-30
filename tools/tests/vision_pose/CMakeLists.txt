# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.16)
set(COMPONENTS main)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../../components/esp_vision_libs")
set(POSE_RUNS 3 CACHE STRING "Timed calls per case")
option(POSE_TRACE "Collect per-stage timings and actual ESP-DL dispatch counts" OFF)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(vision_pose)

if(POSE_TRACE)
    # Instrument build copies only, including the Libs PIE-adapted ESP-DL worker.
    include(trace.cmake)
    trace_source(__idf_esp_vision_libs SOURCES pose.cpp)
    trace_source(__idf_espressif__esp-dl SOURCES dl_module_base.cpp)
endif()
