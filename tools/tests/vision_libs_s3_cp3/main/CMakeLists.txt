# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
if(VISION_S3_AB)
    set(diagnostic "")
    foreach(mode IN ITEMS WORKSPACE DECODE EXTRA INVERT JPEG MASK GRAY)
        if(VISION_S3_${mode})
            if(diagnostic)
                message(FATAL_ERROR "Select a single S3 diagnostic")
            endif()
            string(TOLOWER "${mode}" diagnostic)
        endif()
    endforeach()
    if(VISION_S3_GRAY)
        set(VISION_S3_TRACE OFF)
        set(sources "s3_gray.c")
    elseif(VISION_S3_MASK AND NOT CONFIG_ESP_VISION_LIBS_S3_MEDIAN_PIE)
        if(CONFIG_ESP_VISION_LIBS_S3_MORPHOLOGY_PIE)
            message(FATAL_ERROR "Masked controls need both morphology and median enabled or both disabled")
        endif()
        set(VISION_S3_TRACE OFF)
        set(sources "s3_mask.c")
    elseif(diagnostic)
        set(VISION_S3_TRACE ON)
        set(sources "s3_${diagnostic}.c" "s3_trace.c")
    else()
        set(sources "s3_ab.c")
        if(VISION_S3_TRACE)
            list(APPEND sources "cp3_test.c" "cp3_rows.S" "dma_copy_test.c" "s3_trace.c"
                 "../../vision_libs_p4_accel/main/helpers.c" "../../vision_libs_p4_accel/main/software.c")
        endif()
    endif()
    idf_component_register(SRCS ${sources} PRIV_REQUIRES esp_app_format esp_vision_libs esp_timer esp_hw_support esp_psram freertos heap)
    target_link_libraries(${COMPONENT_LIB} PRIVATE idf::esp_app_format idf::esp_vision_libs idf::esp_timer)
    if(VISION_S3_PACK_BENCHMARK)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE VISION_S3_PACK_BENCHMARK=1)
    endif()
    if(VISION_S3_GRAY AND CONFIG_ESP_VISION_LIBS_S3_PIXEL_PIE)
        target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=evl_s3_gray_rgb565_blocks")
    endif()
    if(VISION_S3_TRACE)
        if(NOT CONFIG_ESP_VISION_LIBS_S3_BITWISE_PIE OR NOT CONFIG_ESP_VISION_LIBS_S3_PIXEL_PIE
                OR NOT CONFIG_ESP_VISION_LIBS_S3_MEDIAN_PIE OR NOT CONFIG_ESP_VISION_LIBS_S3_MORPHOLOGY_PIE
                OR (VISION_S3_INVERT AND NOT CONFIG_ESP_VISION_LIBS_S3_INVERT_PIE)
                OR (NOT VISION_S3_INVERT AND CONFIG_ESP_VISION_LIBS_S3_INVERT_PIE))
            message(FATAL_ERROR "S3 diagnostics require the four options in sdkconfig.cp3 and inversion only in DI")
        endif()
        if(VISION_S3_WORKSPACE)
            target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=evl_workspace_alloc")
        elseif(VISION_S3_DECODE)
            target_link_options(${COMPONENT_LIB} INTERFACE
                "-Wl,--wrap=evl_port_alloc" "-Wl,--wrap=esp_vision_libs_image_transform")
        elseif(VISION_S3_INVERT)
            target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=evl_xtensa_pie_invert_blocks")
        elseif(VISION_S3_JPEG)
            target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=evl_imlib_jpeg_encode_into")
        elseif(NOT diagnostic)
            set_source_files_properties("cp3_test.c" PROPERTIES COMPILE_DEFINITIONS app_main=cp3_admission)
        endif()
        target_compile_definitions(${COMPONENT_LIB} PRIVATE VISION_S3_TRACE=1)
        target_include_directories(${COMPONENT_LIB} PRIVATE "../../../../components/esp_vision_libs/src"
                                   "../../../../components/esp_vision_libs/src/image"
                                   "../../../../components/esp_vision_libs/src/port")
        foreach(func IN ITEMS xtensa_pie_task_allowed xtensa_pie_bitwise
                s3_pie_and s3_pie_nand s3_pie_or s3_pie_nor s3_pie_xor s3_pie_xnor
                s3_rgb565_add s3_rgb565_sub s3_rgb565_rsub s3_rgb565_min s3_rgb565_max s3_rgb565_difference
                s3_threshold_gray1_blocks s3_gray_rgb565_blocks s3_rgb565_gray_blocks s3_yuv422_gray_blocks
                s3_gray3_erode_blocks s3_gray3_dilate_blocks s3_gray3_median_blocks)
            target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=evl_${func}")
        endforeach()
    endif()
    return()
endif()
set(evl_s3_backend "../../../../components/esp_vision_libs/src/backends/xtensa_pie")
idf_component_register(SRCS "cp3_test.c" "cp3_rows.S" "dma_copy_test.c"
                       "${evl_s3_backend}/bitwise_rows.S" "${evl_s3_backend}/pixel_rows.S"
                       "${evl_s3_backend}/morphology_rows.S"
                       "${evl_s3_backend}/median_rows.S"
                       PRIV_REQUIRES esp_hw_support esp_psram freertos heap)
