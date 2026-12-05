# C++ model inference example

This standalone ESP-IDF application uses only the public Libs C ABI from C++17. It loads an embedded ESPDet model, obtains output metadata, mean-filters a synthetic 64×48 GRAY8 image into a caller-owned canvas, borrows its initialized span for inference, copies raw native output tensors into caller-owned buffers, runs the ESPDet task on the same model, draws returned source-coordinate boxes onto that canvas after inference, then unloads the model before destroying its context. It requires neither MicroPython nor Runtime, a camera, LCD or filesystem.

Supply an ESPDet `.espdl` export for the selected chip. For ESP32-P4, the repository's `models/espdet/pico/face/espdet_pico_224_224_face.espdl` is a suitable input. Model assets are supplied separately and are not bundled into the component package. `MEMORY_COPY` lets Libs align and retain the embedded weights; this example does not assume IDF's embedded binary satisfies the 16-byte alignment required by `MEMORY_BORROW`.

The application manifest selects the published `espressif/esp_vision_libs` component. For an unpublished candidate, add an `override_path` to that dependency in `main/idf_component.yml`, pointing to the extracted component. No source elsewhere in ESP-VISION is required apart from the explicitly supplied model file.

From this example directory, with ESP-IDF exported, run:

```sh
: "${ESP_VISION_WORK_DIR:?Set an external build workspace}"
: "${ESP_VISION_MODEL:?Set the absolute path to the target ESPDet model}"
mkdir -p "$ESP_VISION_WORK_DIR/tmp"
export TMPDIR="$ESP_VISION_WORK_DIR/tmp" TMP="$ESP_VISION_WORK_DIR/tmp" TEMP="$ESP_VISION_WORK_DIR/tmp"
idf.py -B "$ESP_VISION_WORK_DIR/model-build" \
  -D SDKCONFIG="$ESP_VISION_WORK_DIR/model-sdkconfig" \
  -D ESP_VISION_LIBS_EXAMPLE_MODEL="$ESP_VISION_MODEL" -D IDF_TARGET=esp32p4 app
```

The defaults enable ESP-DL, PSRAM, a large single application partition, and USB Serial/JTAG console output. Select PSRAM, flash and partition settings for the actual board before flashing. For an application-only update, the installed application offset and partition capacity must match the selected build; this example does not install a partition layout. Default resource limits target the small P4 ESPDet model: 1 MiB PSRAM workspace, 4 MiB persistent PSRAM, and a 4 MiB model arena limit. These are example budgets, not requirements for arbitrary models or a bound on all backend allocations.

The source image bytes are `(x * 3 + y * 5) & 255`. Preprocessing uses mean 0, std 255, no channel swap, nearest sampling, and letterboxing with pad 114. Raw outputs retain the model dtype and quantization; the printed FNV-1a checksums summarize bytes, not probabilities. The mean filter uses radius 1. Detection uses score 0.5, NMS 0.7 and at most 10 results. Empty detections are valid for this synthetic input.

Successful output ends with `ESP_VISION_LIBS_MODEL_INFERENCE PASS operation=0 unload=0 destroy=0`. Earlier lines show model metadata, each output's byte count/checksum and detection boxes in source-image coordinates and a final canvas checksum. The borrowed view performs no allocation or pixel copy; model preprocessing may transform the input. FAIL includes operation and cleanup statuses. Failed cleanup retains its static handle and skips parent destruction while a model remains; a production application chooses its recovery policy. This example demonstrates synchronous integration and ownership, not detection accuracy or a performance benchmark.
