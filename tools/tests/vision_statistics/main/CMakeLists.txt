# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
idf_component_register(SRCS "main.c" PRIV_REQUIRES esp_vision_libs esp_timer heap)
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=evl_image_gray8_counts")
