# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

idf_component_register(
    SRCS
        "src/vision_runtime.c"
        "src/vision_runtime_freertos.c"
        "src/vision_models.cpp"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "src"
    PRIV_REQUIRES freertos heap log soc
)
target_compile_features(${COMPONENT_LIB} PRIVATE c_std_11 cxx_std_17)
