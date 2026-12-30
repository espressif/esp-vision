/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "esp_vision_libs_context.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdio>
#include <cstring>
#ifdef CONFIG_LIBS_TEST_IMAGE
#include "image_contract.h"
#include "image_workload_contract.h"
#endif
#ifdef CONFIG_LIBS_TEST_TFLITE_SINE
#include "model_contract.h"
extern const uint8_t sine_start[] asm("_binary_libs_test_sine_start");
extern const uint8_t sine_end[] asm("_binary_libs_test_sine_end");
alignas(16) static uint8_t sine_model[2488];
#endif

#ifdef CONFIG_LIBS_TEST_TFLITE_CLASSIFICATION
#include "classification_contract.h"
#include "esp_heap_caps.h"
extern const uint8_t classification_start[] asm("_binary_libs_test_classification_start");
extern const uint8_t classification_end[] asm("_binary_libs_test_classification_end");
#endif

extern "C" void app_main(void)
{
    unsigned failures = 0;
    unsigned groups = 0;
    esp_vision_libs_capabilities_t capabilities{};
    if (esp_vision_libs_get_capabilities(&capabilities) != ESP_VISION_LIBS_OK) {
        std::puts("ESP_VISION_LIBS_VALIDATION FAIL reason=capabilities");
        return;
    }
#ifdef CONFIG_LIBS_TEST_IMAGE
    failures += vision_libs_s2_pixel_contract() != 0;
    failures += vision_libs_s2_image_contract() != 0;
    failures += vision_libs_s2_filter_contract() != 0;
    failures += vision_libs_s2_threshold_pack_contract() != 0;
    failures += vision_libs_s2_threshold_count_contract() != 0;
    failures += vision_libs_s2_statistics_contract() != 0;
    failures += vision_libs_s2_math_contract() != 0;
    failures += vision_libs_s2_draw_contract() != 0;
    failures += vision_libs_s2_rgb888_draw_contract() != 0;
    failures += vision_libs_s2_workspace_contract() != 0;
    failures += vision_libs_s2_image_workload_contract() != 0;
    groups += 11;
#endif
#ifdef CONFIG_LIBS_TEST_TFLITE_SINE
    const size_t bytes = static_cast<size_t>(sine_end - sine_start);
    if (bytes != sizeof(sine_model)) {
        ++failures;
    } else {
        std::memcpy(sine_model, sine_start, bytes);
        failures += vision_libs_s2_sine_contract(sine_model, bytes) != 0;
    }
    ++groups;
#endif
#ifdef CONFIG_LIBS_TEST_TFLITE_CLASSIFICATION
    const size_t classification_bytes = static_cast<size_t>(classification_end - classification_start);
    auto *classification_model = static_cast<uint8_t *>(heap_caps_aligned_alloc(16, classification_bytes,
                                                                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!classification_model) {
        std::puts("S2_CLASSIFY_FAIL reason=model_psram_allocation");
        ++failures;
    } else {
        std::memcpy(classification_model, classification_start, classification_bytes);
        failures += vision_libs_s2_tflite_classification_contract(classification_model, classification_bytes, nullptr) != 0;
        heap_caps_free(classification_model);
    }
    ++groups;
#endif
    if (!groups) {
        std::puts("ESP_VISION_LIBS_VALIDATION FAIL reason=no_selected_contracts");
        return;
    }
    std::printf("LIBS_STACK_FREE_MIN %u\n", (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    std::printf("ESP_VISION_LIBS_VALIDATION %s groups=%u failures=%u\n",
                groups && !failures ? "PASS" : "FAIL", groups, failures);
}
