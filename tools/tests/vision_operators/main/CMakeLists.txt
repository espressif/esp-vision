# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
idf_component_register(SRCS "main.c" PRIV_REQUIRES esp_vision_libs esp_timer heap esp_hw_support)
set(generator "${CMAKE_CURRENT_LIST_DIR}/../fixtures.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${generator}"
    "${CMAKE_CURRENT_LIST_DIR}/../../vision_libs_s2/qr_fixture.h" "${CMAKE_CURRENT_LIST_DIR}/../../vision_libs_s2/barcode_contract.c")
execute_process(COMMAND "${PYTHON}" "${generator}" "${CMAKE_CURRENT_BINARY_DIR}/patterns.h"
    COMMAND_ERROR_IS_FATAL ANY)
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(OP_TRACE AND CONFIG_ESP_VISION_LIBS_TEMPLATE_PIE)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=evl_pie_template_dot_u8")
endif()
set(OP_LOOPS 1000 CACHE STRING "Repeated conversions after warmup")
if(NOT OP_LOOPS MATCHES "^[1-9][0-9]*$" OR OP_LOOPS GREATER 1000000)
    message(FATAL_ERROR "OP_LOOPS must be between 1 and 1000000")
endif()
target_compile_definitions(${COMPONENT_LIB} PRIVATE OP_LOOPS=${OP_LOOPS})
