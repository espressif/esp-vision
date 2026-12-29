# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
idf_component_register(SRCS "main.cpp" REQUIRES esp_vision_libs esp_timer heap)
target_compile_definitions(${COMPONENT_LIB} PRIVATE POSE_RUNS=${POSE_RUNS} POSE_TRACE=$<BOOL:${POSE_TRACE}>)
set(model "${CMAKE_CURRENT_LIST_DIR}/../../../../models/espdet/yolo11n-pose/espdet_yolo11n_pose_160_160_coco.espdl")
target_add_binary_data(${COMPONENT_LIB} "${model}" BINARY RENAME_TO pose_model)
