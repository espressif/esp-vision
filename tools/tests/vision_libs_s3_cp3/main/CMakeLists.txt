# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
set(evl_s3_backend "../../../../components/esp_vision_libs/src/backends/xtensa_pie")
idf_component_register(SRCS "cp3_test.c" "cp3_rows.S" "dma_copy_test.c"
                       "${evl_s3_backend}/bitwise_rows.S" "${evl_s3_backend}/pixel_rows.S"
                       "${evl_s3_backend}/morphology_rows.S"
                       "${evl_s3_backend}/median_rows.S"
                       PRIV_REQUIRES esp_hw_support esp_psram freertos heap)
