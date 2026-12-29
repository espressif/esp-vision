# Native Libs contract checks

Build this standalone ESP-IDF app from the repository root with ESP-IDF 5.5 and an ESP32-P4X-EYE. The default profile assumes P4 revision 3.01 or later, 16 MB flash, PSRAM and the USB Serial/JTAG console. For app-only testing, verify both the factory partition offset and the bootloader SRAM layout. This profile uses 256 KiB of L2 cache and 128-byte cache lines, matching the P4X-EYE firmware.

```sh
idf.py -C tools/tests/vision_libs_validation -D IDF_TARGET=esp32p4 build
```

The app reuses the public C fixtures from `tools/tests/vision_libs_s2`. The eleven image groups cover pixels, conversions, filters, threshold packing and counting, statistics, math, drawing, RGB888, workspace limits and combined operations. The other two groups use the repository's quantized sine and person-detection TFLite models. CMake verifies the model hashes. The classification fixture privately links TFLite Micro for an independent comparison.

The default run must end with `ESP_VISION_LIBS_VALIDATION PASS groups=13 failures=0`. Use the Libs public contract validation menu to isolate a failure. Selecting zero groups fails. Use `tools/tests/vision_libs_target` for target-specific acceleration checks. This application checks correctness and does not measure speedup.
