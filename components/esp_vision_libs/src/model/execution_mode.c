/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs/model/model.h"

#if ESP_VISION_LIBS_HAS_INFERENCE
bool esp_vision_libs_model_supports_execution_mode(
    esp_vision_libs_backend_t backend, esp_vision_libs_execution_mode_t mode)
{
    if (mode == ESP_VISION_LIBS_EXECUTION_SINGLE_CORE) {
        return (backend == ESP_VISION_LIBS_ESPDL && ESP_VISION_LIBS_HAS_ESPDL) ||
               (backend == ESP_VISION_LIBS_TFLITE && ESP_VISION_LIBS_HAS_TFLITE);
    }
#if ESP_VISION_LIBS_HAS_ESPDL && defined(CONFIG_FREERTOS_NUMBER_OF_CORES) && CONFIG_FREERTOS_NUMBER_OF_CORES > 1 && \
    (defined(CONFIG_IDF_TARGET_ESP32P4) || defined(CONFIG_IDF_TARGET_ESP32S3))
    return backend == ESP_VISION_LIBS_ESPDL && mode == ESP_VISION_LIBS_EXECUTION_AUTO;
#else
    return false;
#endif
}
#endif
