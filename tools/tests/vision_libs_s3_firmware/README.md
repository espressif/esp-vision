# ESP32-S3-EYE firmware checks

Use an exclusively owned ESP32-S3-EYE with a compatible app partition, 8 MiB PSRAM and a 240 MHz CPU. Preserve the original image and partition layout. Run the scripts in a single foreground EV-MUX session. They require no device files. Only the camera check starts the sensor and LCD. It neither saves nor streams the frames.

## Builds

Use the same source revision, ESP-IDF and board command (`idf.py --board ESP32_S3_EYE build`) with separate build and SDK configuration directories. Keep `esp-vision.bin`, `esp-vision.elf` and `sdkconfig` in each corresponding subdirectory of the results folder.

- `A` disables all five `CONFIG_ESP_VISION_LIBS_S3_*_PIE` switches.
- `B` enables BITWISE, PIXEL, MORPHOLOGY, MEDIAN and INVERT, matching the S3-EYE board defaults.
- `D` starts from B. From the source checkout run `python tools/tests/vision_libs_s3_firmware/instrument.py "$DIAG"` on an expendable, unmodified checkout of the same revision and build that copy. The patch adds private counters. Never ship D.

In D, `image._ab(0)`, `image._ab(1)` and `image._ab(3)` reset the counter and select C, the four-option paths and all five paths including INVERT respectively. `image._ab()` counts completed assembly calls and `image._ab(2)` reports whether at least one completed. Counts may refer to whole buffers, individual rows or just one stage of an operator. For example, SIMPLE edges can use CP3 in the erosion pass. Calling a palette method with `color_palette=None` tests plain conversion. The custom palette case tests the actual lookup.

With INVERT enabled in mode 3, both aligned and two-byte-offset `invert` and `negate` operate in place. Each must complete one CP3 call per frame. The four-option comparison build keeps inversion in C. For that build, omit `with_invert=True` in B1 and B2. The host selects the expected path from the effective configuration and checks D-invert separately for the five-option build.

The `gray.binary.tail` probes compact in place. With an aligned image base, widths 159, 319 and 321 require one CP3 call on each of the 48 rows. The byte-level reference includes unused bits, row padding and the original bytes beyond the compacted image. The 7×1 case stays scalar.

## Runs

Start each script with `device.py`. Concatenate the indicated file if needed, then append one invocation on a fresh line. Each row runs independently. Use the same board for D, A1, B1, B2 and A2. A1 and A2 use A, B1 and B2 use B. The budget is in milliseconds. Allow additional transport time and capture the entire response.

| Tags | Extra file | Invocation |
| --- | --- | --- |
| D, A1, A2 | | `run(budget_ms=230000)` |
| B1, B2 | | `run(budget_ms=230000, with_invert=True)` |
| D-invert | | `run(n=100, invert=True)` |
| D-soak, A1-soak, B2-soak | stress.py | `run_soak(budget_ms=225000)` |
| D-cam | stress.py | `run_camera(4, 250, 240000)` |
| A1-cam, B2-cam | stress.py | `run_camera()` |
| A1-jgc, B2-jgc | jpeg_gc.py | `run_jpeg_gc(n=100, budget_ms=180000)` |

Save CLI results under `runs/` in the results folder. Each tag needs `<tag>-id.json` from `inspect --fields identity,runtime --json`, `<tag>.json` and `<tag>.ndjson` from stdout and stderr of `python --file SCRIPT --completion wait --max-output-chars 350000 --timeout 285000 --json`, and `<tag>.out` containing concatenated `data` from events named `python.output`. Run the host checks from this directory with Python 3.9 or newer.

```sh
python report.py "$RESULTS" --tag D
python report.py "$RESULTS" --tag D-invert --invert --n 100
python stress_report.py "$RESULTS" > "$RESULTS/stress.csv"
python report.py "$RESULTS" > "$RESULTS/operators.csv"
python jpeg_report.py "$RESULTS" A1-jgc B2-jgc > "$RESULTS/jpeg.csv"
```

## Interpretation

The operator script restores inputs outside each timer, alternates paired execution order in D, excludes three warmups and retains every measured call in microseconds. It compares every result and checks metadata, surrounding guards and immutable inputs. The host compares SHA-256 and length against an independent integer implementation in `reference.py`, including packed padding. It verifies CLI receipts, the loaded ELF digest, sample counts and every expected dispatch range. Production timings come from A/B with no diagnostic hooks. The CSV reports per-round and pooled medians and nearest-rank P95, drift within each arm and percentage reduction relative to A. Negative reduction means a slowdown. Inspect drift and tails before interpreting a difference as a gain.

The soak checks 1,000 repetitions each of six operations. Camera runs compare an aligned and offset RGB565 addition before, during and after each QQVGA stream. Review `S3SOAK` and `S3STOP` heap snapshots for persistent changes across checkpoints. The camera CSV rows repeat the post-shutdown heap snapshot for each phase of the same cycle. The sum of per-heap low-water marks is a lower bound because the minima can occur at different times.

JPEG checks use one synthetic QVGA RGB565 source, quality 40 and 4:2:0 sampling. Encoding and 40×30 grayscale decoding exercise both copy modes. Full-size decode must reject in-place expansion beyond the JPEG buffer. The host compares encoded and decoded hashes across arms. This measures repeatability and allocation costs, without evaluating visual quality. Compare default GC with explicit collection every 16 calls on full-size decode. `call` measures just the API, `path` includes input restoration, image construction and scheduled collection, and `observed_drain` includes the entire checked loop and final collection. A positive free-memory jump is a correlation signal. It does not establish the cause of a stall. Keep the raw per-call traces and heap snapshots for investigation.

## Watchdog replay

Add `--uart` to the diagnostic instrumentation step with the ESP32-S3 default UART console enabled. Capture UART0 separately from EV-MUX using an independent receive-only connection. Append `run(markers=True, budget_ms=230000)` to device.py. Preserve the full EV-MUX and UART logs and matching firmware ELF. Use `python replay.py firmware.elf uart.log` to inspect the last marker and reset evidence. Expect 138 cases and 414 consecutive markers. Each triple brackets collection and measurement, serialization and output. The last marker alone cannot identify a reset cause. Check the corresponding S3AB rows, S3END failure count and any panic trace separately.

## Fixed-address tail checks

Append `run(n=300, fixed=True, budget_ms=230000)` on uninstrumented firmware. The two 7×1 and two RGB565 +2-byte cases share an arena. Run `python fixed_report.py A1.log B1.log B2.log A2.log` to verify addresses, clock, sample counts and reference bytes. Each row gives case, ELF digest, source and operand addresses, cold time, P50 and P95 in microseconds. Verify build provenance separately and keep the full diagnostic run for backend counts.

## S3 DevKitC UVC

Use `ESP32_S3_DEVKITC_UVC` in the build command. Keep the 32 KiB instruction cache and the 112 KiB initial heap with PSRAM in A, B and D. Report measurements of the previous board defaults separately to isolate cache and allocation effects from CP3 acceleration.

Use the board's UART0 link for EV-MUX. The native USB pins are in host mode for the camera. Skip the dedicated UART marker build on this setup. Keep the build identity, effective configuration and board name with each result. Only run the LCD workload when the ST7789 is connected.

Run `allocation.py` by itself on both uninstrumented builds. It checks the scalar 7×1 bitmap case, then compares a reusable RGB565 destination with independent copies of a 160×48 grayscale source. Each S3ALLOC row contains the operation, automatic GC flag, sample count, P50, P95 and maximum time in microseconds. Each short batch starts with a collection followed by 12 calls. The final `rgb.continuous` case runs 600 copies with automatic GC enabled and no explicit collection during the stream. The script restores the original GC setting. Keep the full 138-case run too. Isolated batches change allocation order and can hide repeated collections.
