# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
if(NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    return()
endif()
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/../vision_pose/trace.cmake")
function(trace_detector_firmware)
    if(TARGET usermod_esp_vision_platform AND CONFIG_ESP_VISION_LIBS_FEATURES)
        trace_source(__idf_esp_vision_libs SOURCES image_template.c "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/trace.py")
        trace_source(usermod_esp_vision_platform INTERFACE_SOURCES py_image.c "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/trace.py")
    endif()
endfunction()
cmake_language(DEFER CALL trace_detector_firmware)
