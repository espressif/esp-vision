# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
idf_component_register(SRCS "main.c" INCLUDE_DIRS "." REQUIRES esp_vision_libs)
target_compile_features(${COMPONENT_LIB} PRIVATE c_std_11)
