# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
#
# SPDX-License-Identifier: Apache-2.0

function(esp_vision_configure_camera_s3 root)
    idf_component_get_property(camera_target espressif__esp32-camera COMPONENT_LIB)
    idf_component_get_property(camera_dir espressif__esp32-camera COMPONENT_DIR)
    set(original "${camera_dir}/target/esp32s3/ll_cam.c")
    set(patch_file "${root}/tools/patches/esp32-camera-s3-gdma.patch")
    set(patched_dir "${CMAKE_BINARY_DIR}/esp_vision_camera_s3")
    set(patched "${patched_dir}/ll_cam.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${original}" "${patch_file}")

    find_program(camera_patch_command NAMES patch REQUIRED)
    file(MAKE_DIRECTORY "${patched_dir}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env "TMPDIR=${patched_dir}" "TMP=${patched_dir}" "TEMP=${patched_dir}"
            "${camera_patch_command}" --batch --forward --fuzz=0 --output "${patched}"
            "${original}" "${patch_file}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Could not patch esp32-camera S3 GDMA lifecycle: ${output}${error}")
    endif()

    get_target_property(sources ${camera_target} SOURCES)
    list(FIND sources "${original}" original_index)
    if(original_index EQUAL -1)
        message(FATAL_ERROR "Could not find the original S3 camera source in esp32-camera")
    endif()
    list(REMOVE_AT sources ${original_index})
    list(INSERT sources ${original_index} "${patched}")
    set_property(TARGET ${camera_target} PROPERTY SOURCES "${sources}")
endfunction()
