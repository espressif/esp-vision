# ESP32-P4 Libs operator checks

This standalone ESP-IDF test uses synthetic PSRAM images. It needs an ESP32-P4 with PSRAM, flash encryption disabled and USB Serial/JTAG. It does not use a camera, display or application frame loop.

On a normal MicroPython firmware build, execute `python_save.py` and call `run_save("crop-test.jpg")` with an unused filename on a writable volume. It checks grayscale, RGB565 and JPEG crops, edge clipping, source integrity and full JPEG passthrough. Expect `SAVE_ROI_PASS`. The test removes its own output.

From the repository root with ESP-IDF active, select an external build directory and build only the test application.

```sh
export IDF_COMPONENT_MANAGER=0
test -n "$ESP_VISION_WORK_DIR" || exit 1
idf.py -C tools/tests/vision_libs_p4_accel -B "$ESP_VISION_WORK_DIR/p4-accel" \
    -D SDKCONFIG="$ESP_VISION_WORK_DIR/sdkconfig.p4-accel" -D IDF_TARGET=esp32p4 app
```

The base test also supports ESP32-S31-MOSAICO. Use ESP-IDF 6.1 and a fresh build directory. The S31 configuration selects CPU1 and UART0. Hardware encodes appear as `path=s31`. The base S31 test includes 1,000 repeated grayscale encodes. The P4 diagnostic variants below are separate tests.

```sh
idf.py -C tools/tests/vision_libs_p4_accel -B "$ESP_VISION_WORK_DIR/s31-accel" \
    -D SDKCONFIG="$ESP_VISION_WORK_DIR/sdkconfig.s31-accel" -D SDKCONFIG_DEFAULTS=sdkconfig.s31 -D IDF_TARGET=esp32s31 app
```

Use an exclusively owned development board with a compatible bootloader, partition layout and selected application. Flash the test application to the selected app partition and capture the console from reset through `ACCEL_PASS`. A failed check prints `ACCEL_FAIL` and aborts. A JPEG buffer exhaustion diagnostic during each `CONTRACT` check is expected.

## Reading the output

Each pair alternates execution order. `TIME` reports the first call, then P50 and P95 in microseconds over 30 calls after three warmups. The intervals include public dispatch, required copies and cache synchronization. Input preparation, workspace queries, decoding, result comparisons and console output run outside the timers.

- `ENGINE` measures creation with a 128 KiB bitstream budget. `HEAP` measures an extra steady-state encode using the local minimum free heap. These deltas exclude input, caller output, context and stack. They can include concurrent system activity.
- `JPEG` compares identical RGB565 gradients and tiles at quality 40 with 4:2:0 subsampling. A linker wrapper checks software dispatch. Both streams must validate and decode to the requested dimensions. Mean PSNR compares decoded RGB565 with the source, shifting the red, green and blue channels left by 3, 2 and 3 bits with a peak of 255. The fixture requires over 20 dB per image. Bytes and PSNR are averages across three repeated patterns.
- `CONTRACT` covers a short caller buffer, natural-only input alignment, AUTO dispatch and real DMA scratch exhaustion. A test-only driver wrapper injects timeout, excess length, truncation, padding after EOI and reentrant access.
- `DRAW` compares a 320×320 GRAY8 source with both palettes against the staged imlib path at 1× and 1.5×. Channel-first extraction with channel -1 is a no-op that selects the reference. The test compares every output byte on each pair and prints both workspace reservations.
- `SRM` compares a unit-scale RGB565 crop with PPA enabled and forced off. A wrapper verifies each dispatch. Non-unit cases compare Libs nearest-neighbor resize against direct IDF SRM and report pixel differences. Only the unit-scale case requires equality.

## P4 and S31 JPEG decode

For the native decode test alone add `-D VISION_HW_JPEG_DECODE=1` to either build command above, using a fresh build directory. Both arms call `esp_vision_libs_image_decode()` with the queried workspace size. The CPU arm bypasses the hardware backend via a linker wrapper. `DECODE_DISPATCH` counts submissions and full completions in the IDF driver. Timings include engine setup, teardown and the final pixel copy. `DECODE` checks the fixed gradient against software in quantized channel units. `DECODE_PSNR` measures both outputs against every pixel in the original gradient at quality 75, with the RGB565 scaling above. `DECODE_SOAK` checks 1,000 additional decodes per format, heap integrity and DMA heap readings. `DECODE_CONTRACT` covers an incomplete MCU row, a truncated stream, simulated partial DMA with and without enough workspace to retry, shifted input and padded output.

The dedicated Korvo CI runner can run this app-only test with `ESP_VISION_TEST_BOARD=ESP32_S31_KORVO`, `ESP_VISION_TEST_IDF_IMAGE=release-v6.1`, `ESP_VISION_TEST_HARDWARE=1` and `ESP_VISION_TEST_JPEG_DECODE=1`. The native test and regular firmware acceptance share the same board reservation. Read the native measurements in the `native_jpeg_test_s31` log.

Run `python_decode.py` with `run_decode()` appended on default P4 or S31 firmware, or on instrumented P4 firmware. Each case reports the arm, counted completions (instrumented only), P50/P95 in microseconds, sampled PSNR against the original bars or ramp and a SHA-256 digest. Compare the default digests with arm 1. Check `FALLBACK_OK` and `DECODE_PASS` after 1,000 alternating decodes. Only the instrumented build verifies the hardware counter.

`DECODE_RANGE` checks software retry when the matrix setup is skipped and verifies that a separate IDF decoder retains its own colors. `run_decode()` also checks that all 32 neutral steps in a color JPEG remain distinct in the green channel.

With a camera attached, call `run_camera()` separately. After three warmups, capture 30 QVGA RGB565 frames and encode each once at quality 85 with 4:2:0 sampling. The instrumented build rotates the order of software (0), IDF limited-range hardware (4) and full-range hardware (1) on each JPEG. `CAM` reports frame number, arm, byte count, decode time in microseconds and PSNR against the original frame. The default checks every pixel outside the timer and can take several minutes. For faster sampling use `run_camera(10, 37)`. Results depend on the scene.

## Extended P4X-EYE diagnostics

Start from two matching checkouts with submodules initialized. Set `DIAG` to an expendable, unmodified checkout. Run `python tools/tests/vision_libs_p4_accel/instrument.py "$DIAG"` from the source checkout. Build **only in the diagnostic copy**, using new SDK configuration and build paths. For native tests add `-D VISION_P4_DIAGNOSTIC=1` to the command above. For firmware use the repository's board command with `--board ESP32_P4X_EYE` and the normal component manager. The diagnostic profile enables optional kernels and barcode support in the native app. Never ship either instrumented image.

Use a single foreground task. Arm A suppresses candidate dispatch and arm B permits it. PIE counters are incremented on assembly returns, PPA and firmware JPEG counters on success. The indexed compositor records a CPU branch. The mask bits are 1 for PIE, 2 for PPA, 4 for JPEG encoding, 8 for indexed CPU and 16 for JPEG decoding. Counts refer to inner calls, not accelerated pixels. A mixed operator can still have scalar stages. `OP` and `SW` report microseconds, `HELP` reports nanoseconds per call in batches of 64. `complete=0` marks incomplete memory accounting. Camera reservation checks exercise the ownership protocol without starting a sensor. The simulated uncertain stop disables PPA until reset.

For the Python image, concatenate `python_ab.py`, `python_sw.py` and `python_extra.py` in that order, then append one invocation per run. Run through a connected EV-MUX session. Use `run('all', 30)`, then repeat with `sw`, `extra`, `orient` and `edges`. Use `run('file', 30, path='/unique.jpg')` and `run('io', 30, path='/unique.bmp')` with fresh paths for JPG, BMP, PGM and PPM. The host must release the test filesystem first. Existing files are refused. The flush case requires preview capacity and checks encoding only. This profile expects disabled built-in palettes and PNG encoding.

Check every `PYEND` and individual `PYAB` record. Compare digests, guards, hit masks, median and P95. JPEG `review` requires checking decoded dimensions, sampling, size and quality. Use the same software decoder for both encoders and sample 512 pixels for PSNR. Saving RGB565 to BMP or PPM can count PIE rows during the intermediate render. The file codec itself runs on the CPU. Python heap deltas exclude native allocations. Results describe this configuration only. Separate default builds are required to evaluate changes to shipping settings.

Run `soak()` separately to check 1,000 threshold and 1,000 grayscale encoding calls. The flush test waits 130 ms outside each timed invocation to let preview slots drain.

## PPA cache measurements

In the instrumented checkout configure a separate standalone build with `-D VISION_P4_PROFILE=1` and the 128-byte L2 cache line configuration in this test's defaults. This selects the profiler instead of the full operator suite. Each `COST` group compares the software control (0), the former 64 KiB PPA preference (3) and the current dispatch (1). Check actual masks, byte equality and guard regions. Offset 16 retains PIE alignment but loses PPA output alignment. Offset 2 loses both.

Each arm primes the same addresses before timing. `cold=0` leaves CPU writes in cache, `cold=1` writes back and invalidates, and `cold=2` writes back without requesting eviction. Large spans may already have evicted earlier lines. The driver wrappers measure image-sized cache calls of at least 4096 bytes. `wb` includes C2M with invalidate, `inv` is the driver's separate pre-DMA invalidation and `post` is the Libs post-DMA invalidation. `engine` is the rest of the blocking driver call including submission and waiting. `read` times a separate CPU read of one byte per 128-byte line after the operation. Values are medians in microseconds. The total includes other API work and has its own percentile calculation.

On the diagnostic firmware append `python_ppa.py` to `python_ab.py` and call `run_ppa(30, (0, 1, 3), only='320x240', controls=30)`. Repeat with `480x480`, `640x480`, `640x560`, `640x576` and `640x640`. The last three groups check full and partial grayscale fills above and below the paired-fill threshold. The first three groups also check a fill starting at X=7 with untouched pixels on both sides. Results follow the listed arm order. Verify `PPAEND`, every mask and the independently constructed expected bytes, including all pixels outside each ROI. A timeout or `PPAINCOMPLETE` does not establish full coverage.

## Independent builds and camera handoff

Use separate build directories and sdkconfig files for each variant. Start from this test's defaults with both `CONFIG_ESP_VISION_LIBS_PPA_SRM` and `CONFIG_ESP_VISION_LIBS_RGB565_PIE` disabled for A. Choose one of these builds at a time.

- `-D VISION_P4_RESOURCE=1` measures 13 transforms. Enable only PPA_SRM for B. Add `-D VISION_P4_RESOURCE_TRACE=1` to a third B build to count successful driver calls. Each worker gets a fresh stack. Compare the first call, steady loop, context destruction and camera handoff. The driver client is shared and remains outside context accounting.
- `-D VISION_P4_ROWCOPY=1` measures RGB565 vertical flip and opaque drawing. Enable only RGB565_PIE for B. Add `-D VISION_P4_ROWCOPY_TRACE=1` to a third B build for completed PIE rows. Mode 0 rewrites both inputs and the output, mode 1 writes the active input and output, and mode 2 reuses the pair with a one-byte output perturbation. A 2-byte source offset exercises shifted loads. A 4-byte offset on both buffers tests fallback. The trace build also checks 768 combinations of widths, offsets and strides against a byte copy and guards.

For firmware, concatenate `python_ab.py` and `python_ppa.py`. Append `run_production()` on an uninstrumented image or `run_production(diagnostic=True)` on the diagnostic image. Run `run_soak()` separately for 1,000 checks per 480×480 operation. Compare default P4X-EYE A with B enabling PPA_FILL, PPA_BLEND and PPA_SRM together. RGB565_PIE and DRAW_FILL_PIE are already on in A. Run A1, B1, B2, A2 on one board with a restart between rounds. Keep each build's sdkconfig, esp-vision.bin and esp-vision.elf in pyA or pyB under the results directory.

Save the CLI inspect JSON as TAG-id.json, the Python completion receipt as TAG.json and the machine event stream as TAG.ndjson for each round and the diagnostic run (TAG D-bench). Run `python production_report.py RESULTS_DIR > comparison.csv`. The tool checks the running ELF against the two production binaries, option differences, expected cases, independent pixel checks, guards, input integrity and diagnostic masks. Only the diagnostic run counts dispatch. It reports the median and nearest-rank P95 in microseconds from pooled raw production samples. Positive reduction means faster. Compare same-arm drift before interpreting small changes.

Run `python_camera.py` independently with an attached camera and panel. Append `run_camera()` for three start/stop cycles or `run_camera(4, 250, 250000)` for 1,000 VGA frames. Diagnostic builds check PPA before and after streaming, PIE while streaming and hardware JPEG throughout. Verify CAMEND and every CAMSTOP. The foreground loop calls the LCD API and checks JPEG markers, sampled decode metadata and guard regions. It does not inspect panel output. To investigate JPEG latency, use `run_camera(2, 250, 175000, probe_gc=True)`. Odd cycles collect every 16 frames outside the JPEG timer. Include the separately reported collection cost when assessing responsiveness.

## Fill fallback checks

Use `-D VISION_P4_FILL=1` for the standalone fill test. Start with PPA_SRM, PPA_FILL and DRAW_FILL_PIE disabled. Compare both fill options off (A), each in isolation and both on (B). Run the production pair in A1, B1, B2, A2 order. Add `-D VISION_P4_FILL_TRACE=1` to a separate B build to count successful PPA submissions and completed PIE spans. Each case checks an independent pixel oracle, padding and guards. Inspect the cold peak, repeated calls and retained driver memory separately. Reject incomplete runs, panics and missing ACCEL_PASS.

In firmware run `run_production(fill_controls=True)` on each build and `run_production(diagnostic=True, fill_controls=True)` separately on the diagnostic build. Append `-check` to each production tag, use `D-check` for the diagnostic run and pass `--fill-controls` to the report script. The 12 controls use 100 timed calls each. The 63-byte grayscale and 62-byte RGB565 spans stay scalar. Their 64-byte neighbors can use PIE. An offset of two bytes always excludes PPA. Tight whole-row fills at that offset can use one PIE call for the aligned interior of the entire span. Compare the counts with these expectations before interpreting speedups.
