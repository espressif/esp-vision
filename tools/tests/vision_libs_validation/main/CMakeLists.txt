# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
idf_component_register(SRCS "main.cpp"
    INCLUDE_DIRS "." "${ESP_VISION_LIBS_TEST_FIXTURES_DIR}"
    REQUIRES esp_vision_libs
    PRIV_REQUIRES heap esp_timer freertos)
if(CONFIG_LIBS_TEST_IMAGE)
    target_sources(${COMPONENT_LIB} PRIVATE "${ESP_VISION_LIBS_TEST_FIXTURES_DIR}/image_contract.c"
        "${ESP_VISION_LIBS_TEST_FIXTURES_DIR}/image_workload_contract.c")
endif()
if(CONFIG_LIBS_TEST_TFLITE_SINE)
    file(SHA256 "${ESP_VISION_LIBS_SINE_MODEL}" sine_hash)
    if(NOT sine_hash STREQUAL "b8ba5f16b2427f043058c4ee9d22558dc31a7f162a0e2f053712118088d524dc")
        message(FATAL_ERROR "Sine contract requires the pinned quantized model fixture")
    endif()
    target_sources(${COMPONENT_LIB} PRIVATE "${ESP_VISION_LIBS_TEST_FIXTURES_DIR}/model_contract.c")
    target_add_binary_data(${COMPONENT_LIB} "${ESP_VISION_LIBS_SINE_MODEL}" BINARY RENAME_TO "libs_test_sine")
endif()
target_compile_features(${COMPONENT_LIB} PRIVATE c_std_11 cxx_std_17)

if(CONFIG_LIBS_TEST_TFLITE_CLASSIFICATION)
    # CONFIG values are available here, after IDF's early requirement scan.
    # The pinned package is already resolved by Libs' component manifest.
    idf_component_get_property(classification_tflite espressif__esp-tflite-micro COMPONENT_LIB)
    target_link_libraries(${COMPONENT_LIB} PRIVATE ${classification_tflite})
    if(NOT IS_ABSOLUTE "${ESP_VISION_LIBS_CLASSIFICATION_MODEL}")
        message(FATAL_ERROR "ESP_VISION_LIBS_CLASSIFICATION_MODEL must be an absolute path")
    endif()
    file(SHA256 "${ESP_VISION_LIBS_CLASSIFICATION_MODEL}" classification_hash)
    if(NOT classification_hash STREQUAL "808cfdfc0cf3a6fa6f6fa26bfa379ea97c16d5db7334637766e39c3408502e9d")
        message(FATAL_ERROR "Classification contract requires the pinned person_detect.tflite model")
    endif()
    target_sources(${COMPONENT_LIB} PRIVATE "${ESP_VISION_LIBS_TEST_FIXTURES_DIR}/classification_contract.cpp")
    target_add_binary_data(${COMPONENT_LIB} "${ESP_VISION_LIBS_CLASSIFICATION_MODEL}" BINARY RENAME_TO "libs_test_classification")
endif()
