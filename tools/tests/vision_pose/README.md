# P4X-EYE pose comparison

Build the native test from the repository root in an ESP-IDF environment. Use separate output directories for production timings and diagnostic traces. The test embeds the repository's 160×160 YOLO11n pose model. It expects a 16 MiB P4X-EYE with PSRAM and a factory app at 0x10000 with room for the image. Verify the installed layout before application-only flashing.

```sh
app=tools/tests/vision_pose
out="${ESP_VISION_WORK_DIR:?}/native-pose"
idf.py -C "$app" -B "$out" -D IDF_TARGET=esp32p4 -D SDKCONFIG="$out/sdkconfig" -D POSE_TRACE=OFF app
idf.py --board ESP32_P4X_EYE -B "$ESP_VISION_WORK_DIR/firmware-pose" build
```

Record the SDK version, sdkconfig, ELF hashes and model SHA-256. Save the independent app's USB Serial/JTAG log. On the firmware build use Device Core to run `python_pose.py` in RAM with `MODEL` set to a verified copy of the same model on board. Save the Python output. Each mode runs one warmup followed by three timed calls by default. Set the CMake variable `POSE_RUNS` and Python global `RUNS` to the same positive number to change the length. Run `python tools/tests/vision_pose/report.py native.log firmware.log` with `--runs N` if changed.

The tests use 320×240 RGB565 black and repeating byte ramps. Zero threshold on the ramp forces nonempty results to exercise result ordering and all 17 keypoints. This checks data handling only. Use separate person fixtures for accuracy testing. Python compares the full returned objects and overwrites the original image in a callback. The interrupt case raises `KeyboardInterrupt` inside Python. Physical interrupts and reset testing are separate.

For diagnostic builds set `-D POSE_TRACE=ON` for the app and `-D CMAKE_PROJECT_INCLUDE="$PWD/tools/tests/vision_pose/firmware.cmake"` for firmware. Pass `--trace` to the report for this pair. The CMake scripts instrument private build copies. Use only the supplied single-model workload with tracing. Each firmware TRACE line contains the service flag, VM and inference cores, inference and VM stack watermarks in bytes, then preprocessing, inference, postprocessing, snapshot copy, worker runtime, VM wait including callbacks, and result packaging in microseconds. These intervals overlap. Native POSE lines include the per-core ESP-DL worker dispatch counts after the three stage times. HEAP reports free bytes and largest blocks. Reported P50/P95 use nearest rank, and calls/s uses the sum of per-call times, excluding logging and warmups. Use uninstrumented builds for latency comparisons.
