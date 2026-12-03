# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.16)
set(ESP_VISION_LIBS_EXAMPLE_MODEL "" CACHE FILEPATH "ESPDet .espdl model to embed")
if(NOT EXISTS "${ESP_VISION_LIBS_EXAMPLE_MODEL}" OR IS_DIRECTORY "${ESP_VISION_LIBS_EXAMPLE_MODEL}")
    message(FATAL_ERROR "Set ESP_VISION_LIBS_EXAMPLE_MODEL to an ESPDet .espdl file for the selected chip")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esp_vision_libs_model_inference)
