# ESP32-S3 PIE admission test

This standalone ESP-IDF test app runs six 16-byte PIE bitwise kernels and inversion on an ESP32-S3 with the same input and output buffers as scalar C. It checks odd packed rows, tails, padded rows, both exact in-place aliases and scalar fallback on misaligned buffers. The pixel checks cover all 256 GRAY8 levels for RGB565 conversion and single-range bitmap compaction, including inverse thresholds, a misaligned bitmap output and exact in-place compaction. The fixture also checks that an initially unpinned task becomes pinned on its first CP3 use and that two tasks on each core preserve all eight Q registers across preemption. The test uses dedicated tasks outside ESP-VISION firmware.

With ESP-IDF v5.5.6 exported and `ESP_VISION_WORK_DIR` pointing to a writable workspace, run from the repository root:

```sh
mkdir -p "$ESP_VISION_WORK_DIR/tmp"
export TMPDIR="$ESP_VISION_WORK_DIR/tmp" TMP="$ESP_VISION_WORK_DIR/tmp" TEMP="$ESP_VISION_WORK_DIR/tmp"
cp3_build="$ESP_VISION_WORK_DIR/build/s3-cp3"
idf.py -C tools/tests/vision_libs_s3_cp3 -B "$cp3_build" -DIDF_TARGET=esp32s3 -DSDKCONFIG="$cp3_build/sdkconfig" build
```

The ESP32-S3-EYE factory app starts at `0x10000` in its ESP-VISION 8 MiB layout. Confirm the target's installed layout matches, and set `S3_PORT` to the physical programming port. The fixture console uses the native USB Serial/JTAG controller, which also supports entering ROM download mode through esptool.

```sh
idf.py -C tools/tests/vision_libs_s3_cp3 -B "$cp3_build" -p "$S3_PORT" app-flash monitor
```

Capture `CP3_AFFINITY`, both `CP3_CONTEXT` lines, `CP3_PIXEL_LAYOUTS`, `CP3_RGB565_LAYOUTS`, `CP3_MORPH_LAYOUTS`, `CP3_MEDIAN_LAYOUTS`, the `CP3_BENCH` samples summary and `VISION_LIBS_S3_CP3_PASS`. The color check covers all 65,536 RGB565 input values. The RGB565 arithmetic checks cover both exact output aliases. The morphology checks cover all ten cutoffs for both erosion and dilation, and the median compares 3,200 rank-four windows with an independent scalar sort. The preemption check also verifies the CP3 byte shift register. The timing covers a 320×24 aligned buffer with per-row dispatch and uses nearest-rank P50/P95 in CPU cycles after four warm-ups. The matched scalar and PIE bitwise kernels both use zero per-call workspace. Qualify the Libs and Python entry points separately before enabling production dispatch.

The fixture also compares the ESP-IDF AHB GDMA driver with `memcpy` on the same caller buffers. The timed copy includes submission and the completion wait. Each sample checks the complete output and guard bytes after dirtying the destination cache lines. `S3_GDMA_COPY` reports nearest-rank P50/P95 and system heap snapshots. The standalone fixture reserves the DMA driver only during each comparison. For the S3-EYE's octal PSRAM coverage, add `-DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.psram"` to the build command and use a fresh build directory with a separate sdkconfig. PSRAM cases copy full 320×240 GRAY8 and RGB565 frames.
