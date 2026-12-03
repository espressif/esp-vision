# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
idf_component_register(SRCS "main.cpp" REQUIRES esp_vision_libs heap)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_17)
if(CONFIG_ESP_VISION_LIBS_ESPDL)
    target_add_binary_data(${COMPONENT_LIB} "face.espdl" BINARY RENAME_TO face)
endif()
if(CONFIG_ESP_VISION_LIBS_TFLITE)
    target_add_binary_data(${COMPONENT_LIB} "sine.tflite" BINARY RENAME_TO sine)
endif()
