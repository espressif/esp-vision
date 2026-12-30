# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
idf_component_register(SRCS "main.cpp" REQUIRES esp_vision_libs esp_timer heap)
set(models "${CMAKE_CURRENT_LIST_DIR}/../../../../models/pp_ocr_v6")
target_add_binary_data(${COMPONENT_LIB} "${models}/pp_ocr_v6_rec_s8.espdl" BINARY RENAME_TO ocr_model)
target_add_binary_data(${COMPONENT_LIB} "${models}/pp_ocr_v6_charset.dat" BINARY RENAME_TO dictionary)
