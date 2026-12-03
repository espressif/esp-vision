# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
idf_component_register(SRCS "main.cpp" INCLUDE_DIRS "." REQUIRES esp_vision_libs)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_17)
target_add_binary_data(${COMPONENT_LIB} "${ESP_VISION_LIBS_EXAMPLE_MODEL}" BINARY RENAME_TO example_model)
