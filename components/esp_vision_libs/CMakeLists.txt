# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

set(evl_sources
        "src/capabilities.c"
        "src/context.c"
        "src/image_view.c"
        "src/port/idf_port.c")
set(evl_includes "src" "src/port")
set(evl_dependencies heap esp_timer freertos)
# ESP-IDF expands component requirements before evaluating sdkconfig.
if(IDF_TARGET STREQUAL "esp32p4" OR IDF_TARGET STREQUAL "esp32s31")
    list(APPEND evl_dependencies esp_driver_ppa esp_hw_support esp_mm esp_driver_jpeg)
    if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
        list(APPEND evl_dependencies esp_driver_dma)
    endif()
endif()
if(CONFIG_ESP_VISION_LIBS_PNG_DECODE)
    if(NOT CONFIG_ESP_VISION_LIBS_CODEC)
        message(FATAL_ERROR "ESP_VISION_LIBS_PNG_DECODE requires ESP_VISION_LIBS_CODEC")
    endif()
    list(APPEND evl_sources "src/backends/png/png_preflight.c" "src/backends/png/png_stream.c" "src/backends/png/png_decode.c")
    list(APPEND evl_includes "src/backends/png")
    list(APPEND evl_dependencies espressif__libpng espressif__zlib)
endif()
if(CONFIG_ESP_VISION_LIBS_IMAGE)
    include("${CMAKE_CURRENT_LIST_DIR}/src/image/image.cmake")
    list(APPEND evl_sources "src/backends/imlib/port/imlib_scope.c")
    set(evl_native_sources ${EVL_IMAGE_SOURCES})
    if(CONFIG_ESP_VISION_LIBS_PPA_FILL OR CONFIG_ESP_VISION_LIBS_PPA_SRM OR CONFIG_ESP_VISION_LIBS_PPA_BLEND)
        list(APPEND evl_sources "src/backends/ppa/evl_ppa.c")
        list(APPEND evl_includes "src/backends/ppa")
    endif()
    if(CONFIG_ESP_VISION_LIBS_PPA_FILL)
        set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_drawing.c"
            APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_USE_PPA_FILL=1)
    endif()
    if(CONFIG_ESP_VISION_LIBS_PPA_SRM)
        set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_transform.c"
            APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_USE_PPA_SRM=1)
    endif()
    if(CONFIG_ESP_VISION_LIBS_PPA_BLEND)
        set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_math.c"
            APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_USE_PPA_BLEND=1)
    endif()
    if((CONFIG_IDF_TARGET_ESP32P4 OR (CONFIG_IDF_TARGET_ESP32S31 AND NOT CONFIG_FREERTOS_UNICORE))
            AND CONFIG_SOC_CPU_HAS_PIE
            AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
        list(APPEND evl_sources "src/backends/riscv_pie/bitwise.c" "src/backends/riscv_pie/bitwise_rows.S"
            "src/backends/riscv_pie/gaussian.c" "src/backends/riscv_pie/gaussian_rows.S")
        set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_pointwise.c"
            "${CMAKE_CURRENT_LIST_DIR}/src/image/image_filters.c" APPEND PROPERTY
            COMPILE_DEFINITIONS ESP_VISION_LIBS_RISCV_PIE=1)
        if(CONFIG_ESP_VISION_LIBS_RGB565_PIE)
            list(APPEND evl_sources "src/backends/riscv_pie/rgb565_rows.S")
            if(CONFIG_IDF_TARGET_ESP32P4)
                set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_math.c"
                    "${CMAKE_CURRENT_LIST_DIR}/src/image/image_transform.c"
                    APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_RISCV_PIE_COPY=1)
            endif()
            set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/backends/riscv_pie/bitwise.c"
                APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_RISCV_PIE_RGB565=1)
        endif()
        if(CONFIG_ESP_VISION_LIBS_CONVERSION_PIE)
            list(APPEND evl_sources "src/backends/riscv_pie/conversion.c" "src/backends/riscv_pie/conversion_rows.S")
            set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_transform.c"
                APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_RISCV_PIE_CONVERSION=1)
        endif()
        if(CONFIG_ESP_VISION_LIBS_THRESHOLD_PIE)
            list(APPEND evl_sources "src/backends/riscv_pie/threshold_rows.S")
            set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_pointwise.c"
                APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_RISCV_PIE_THRESHOLD=1)
            if(CONFIG_ESP_VISION_LIBS_THRESHOLD_INPLACE_PIE)
                set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_pointwise.c"
                    APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_RISCV_PIE_THRESHOLD_INPLACE=1)
            endif()
        endif()
        if(CONFIG_ESP_VISION_LIBS_TEMPLATE_PIE)
            list(APPEND evl_sources "src/backends/riscv_pie/template_dot.S")
            set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/task/image_template.c"
                APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_RISCV_PIE_TEMPLATE=1)
        endif()
        if(CONFIG_ESP_VISION_LIBS_AREA_PIE)
            list(APPEND evl_sources "src/backends/riscv_pie/area_rows.S")
            set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_transform.c"
                APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_RISCV_PIE_AREA=1)
        endif()
        if(CONFIG_ESP_VISION_LIBS_DRAW_COMPOSITE_PIE)
            list(APPEND evl_sources "src/backends/riscv_pie/draw_composite_rows.S")
            set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_math.c"
                APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_RISCV_PIE_DRAW_COMPOSITE=1)
        endif()
        if(CONFIG_ESP_VISION_LIBS_DRAW_FILL_PIE)
            list(APPEND evl_sources "src/backends/riscv_pie/fill_rows.S")
            set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/backends/imlib/image/image_drawing.c"
                APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_RISCV_PIE_DRAW_FILL=1)
        endif()
        set(evl_neighborhood_pie_definitions "")
        if(CONFIG_ESP_VISION_LIBS_MEDIAN_PIE)
            list(APPEND evl_neighborhood_pie_definitions ESP_VISION_LIBS_RISCV_PIE_MEDIAN=1)
        endif()
        if(CONFIG_ESP_VISION_LIBS_MORPHOLOGY_PIE)
            list(APPEND evl_neighborhood_pie_definitions ESP_VISION_LIBS_RISCV_PIE_MORPHOLOGY=1)
        endif()
        if(evl_neighborhood_pie_definitions)
            list(APPEND evl_sources "src/backends/riscv_pie/neighborhood.c" "src/backends/riscv_pie/neighborhood_rows.S")
            set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_neighborhood.c"
                "${CMAKE_CURRENT_LIST_DIR}/src/backends/riscv_pie/neighborhood.c"
                "${CMAKE_CURRENT_LIST_DIR}/src/backends/riscv_pie/neighborhood_rows.S"
                APPEND PROPERTY COMPILE_DEFINITIONS ${evl_neighborhood_pie_definitions})
        endif()
    endif()
    if(CONFIG_IDF_TARGET_ESP32S3 AND CMAKE_C_COMPILER_ID STREQUAL "GNU" AND
        (CONFIG_ESP_VISION_LIBS_S3_BITWISE_PIE OR CONFIG_ESP_VISION_LIBS_S3_INVERT_PIE OR
         CONFIG_ESP_VISION_LIBS_S3_PIXEL_PIE OR
         CONFIG_ESP_VISION_LIBS_S3_MORPHOLOGY_PIE OR CONFIG_ESP_VISION_LIBS_S3_MEDIAN_PIE))
        list(APPEND evl_sources "src/backends/xtensa_pie/bitwise.c" "src/backends/xtensa_pie/bitwise_rows.S")
        if(CONFIG_ESP_VISION_LIBS_S3_BITWISE_PIE)
            set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_pointwise.c"
                APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_XTENSA_PIE_BITWISE=1)
        endif()
        if(CONFIG_ESP_VISION_LIBS_S3_INVERT_PIE)
            set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_filters.c"
                APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_XTENSA_PIE_INVERT=1)
        endif()
        if(CONFIG_ESP_VISION_LIBS_S3_PIXEL_PIE)
            list(APPEND evl_sources "src/backends/xtensa_pie/pixel_rows.S")
            set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_pointwise.c"
                "${CMAKE_CURRENT_LIST_DIR}/src/image/image_transform.c"
                APPEND PROPERTY COMPILE_DEFINITIONS ESP_VISION_LIBS_XTENSA_PIE_PIXEL=1)
        endif()
        if(CONFIG_ESP_VISION_LIBS_S3_MORPHOLOGY_PIE OR CONFIG_ESP_VISION_LIBS_S3_MEDIAN_PIE)
            list(APPEND evl_sources "src/backends/xtensa_pie/neighborhood.c")
            set(s3_neighborhood_definitions "")
            if(CONFIG_ESP_VISION_LIBS_S3_MORPHOLOGY_PIE)
                list(APPEND evl_sources "src/backends/xtensa_pie/morphology_rows.S")
                list(APPEND s3_neighborhood_definitions ESP_VISION_LIBS_XTENSA_PIE_MORPHOLOGY=1)
            endif()
            if(CONFIG_ESP_VISION_LIBS_S3_MEDIAN_PIE)
                list(APPEND evl_sources "src/backends/xtensa_pie/median_rows.S")
                list(APPEND s3_neighborhood_definitions ESP_VISION_LIBS_XTENSA_PIE_MEDIAN=1)
            endif()
            set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/image/image_neighborhood.c"
                "${CMAKE_CURRENT_LIST_DIR}/src/backends/xtensa_pie/neighborhood.c"
                APPEND PROPERTY COMPILE_DEFINITIONS ${s3_neighborhood_definitions})
        endif()
    endif()
    if(CONFIG_ESP_VISION_LIBS_FEATURES)
        list(APPEND evl_native_sources ${EVL_FEATURES_SOURCES})
    endif()
    if(CONFIG_ESP_VISION_LIBS_CODEC)
        list(APPEND evl_native_sources ${EVL_CODEC_SOURCES})
        if(CONFIG_ESP_VISION_LIBS_P4_JPEG_ENCODER)
            list(APPEND evl_sources "src/backends/p4_jpeg/encoder.c")
        endif()
        if(CONFIG_ESP_VISION_LIBS_HW_JPEG_DECODER)
            list(APPEND evl_sources "src/backends/hw_jpeg/decoder.c")
        endif()
    endif()
    list(APPEND evl_sources ${evl_native_sources})
    list(APPEND evl_includes ${EVL_IMAGE_INCLUDE_DIRS})
endif()
if(CONFIG_ESP_VISION_LIBS_TFLITE OR CONFIG_ESP_VISION_LIBS_ESPDL)
    list(APPEND evl_sources "src/evl_utf8.c" "src/model/model.cpp" "src/model/execution_mode.c" "src/model/preprocess.cpp" "src/task/classifier.cpp")
    list(APPEND evl_includes "src/model" "src/task" "src/image")
endif()
if(CONFIG_ESP_VISION_LIBS_ESPDL)
    list(APPEND evl_sources "src/task/ocr_kernel.c")
endif()
if(CONFIG_ESP_VISION_LIBS_TFLITE)
    list(APPEND evl_includes "src/backends/tflite")
    list(APPEND evl_sources "src/backends/tflite/tflite_backend.cpp")
endif()
if(CONFIG_ESP_VISION_LIBS_ESPDL)
    list(APPEND evl_sources "src/backends/esp_dl/espdl_backend.cpp" "src/backends/esp_dl/preprocess.cpp" "src/backends/esp_dl/postprocess.cpp" "src/task/detector.cpp" "src/task/ocr_detector.cpp" "src/task/ocr_recognizer.cpp" "src/task/pose.cpp")
    list(APPEND evl_includes "src/backends/esp_dl" "src/backends/esp_dl/third_party/espdl_schema")
endif()
if(CONFIG_ESP_VISION_LIBS_TRACKING)
    list(APPEND evl_sources "src/task/tracking.cpp" "src/backends/esp_dl/tracking/nanotrack.cpp" "src/backends/esp_dl/tracking/tracker.cpp")
    list(APPEND evl_includes "src/task" "src/backends/esp_dl/tracking")
endif()
if(CONFIG_ESP_VISION_LIBS_BARCODE)
    list(APPEND evl_sources "src/task/barcode.cpp" "src/backends/zxing/barcode.cpp")
    list(APPEND evl_includes "src/task")
endif()
idf_component_register(
    SRCS ${evl_sources}
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS ${evl_includes}
    PRIV_REQUIRES ${evl_dependencies}
)
target_compile_features(${COMPONENT_LIB} PRIVATE c_std_11 cxx_std_17)
if(CONFIG_ESP_VISION_LIBS_HW_JPEG_DECODER)
    # A PPA-only consumer can introduce its DMA2D reference after the Libs archive was scanned.
    # Pull in the wrapper even when no JPEG decode symbol is otherwise referenced.
    target_link_options(${COMPONENT_LIB} INTERFACE
        "-Wl,--wrap=dma2d_register_rx_event_callbacks"
        "-Wl,--undefined=__wrap_dma2d_register_rx_event_callbacks")
endif()
if(CONFIG_ESP_VISION_LIBS_TFLITE)
    include("${CMAKE_CURRENT_LIST_DIR}/cmake/tflite_oom.cmake")
    evl_configure_tflite_oom("${CMAKE_CURRENT_LIST_DIR}")
endif()
if(CONFIG_ESP_VISION_LIBS_IMAGE)
    foreach(image_source IN LISTS evl_native_sources)
        set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/${image_source}" APPEND PROPERTY
            COMPILE_DEFINITIONS ${EVL_IMAGE_DEFINITIONS})
        set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/${image_source}" APPEND PROPERTY
            COMPILE_OPTIONS "-include" "${CMAKE_CURRENT_LIST_DIR}/${EVL_IMAGE_FORCE_INCLUDE}")
        if(image_source MATCHES "/third_party/upstream/")
            set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/${image_source}" APPEND PROPERTY COMPILE_OPTIONS "-O3")
        endif()
    endforeach()
endif()
if(CONFIG_ESP_VISION_LIBS_ESPDL)
    include("${CMAKE_CURRENT_LIST_DIR}/cmake/espdl_arena.cmake")
    evl_configure_espdl_arena("${CMAKE_CURRENT_LIST_DIR}")
    include("${CMAKE_CURRENT_LIST_DIR}/cmake/espdl_ownership.cmake")
    evl_configure_espdl_ownership("${CMAKE_CURRENT_LIST_DIR}")
    include("${CMAKE_CURRENT_LIST_DIR}/cmake/espdl_pie.cmake")
    evl_configure_espdl_pie("${CMAKE_CURRENT_LIST_DIR}")
endif()

if(CONFIG_ESP_VISION_LIBS_BARCODE)
    include("${CMAKE_CURRENT_LIST_DIR}/cmake/barcode.cmake")
    evl_configure_barcode("${CMAKE_CURRENT_LIST_DIR}")
    target_link_libraries(${COMPONENT_LIB} PRIVATE ZXing::ZXing)
    set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/src/backends/zxing/barcode.cpp" APPEND PROPERTY COMPILE_OPTIONS "-fexceptions")
endif()
