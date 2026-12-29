# Paired image operator checks

From the repository root build the native application using `idf.py -C tools/tests/vision_operators -B "$OUT" -D IDF_TARGET=esp32p4 -D SDKCONFIG="$OUT/sdkconfig" app`. Use an external build directory. Build the firmware separately with `idf.py --board ESP32_P4X_EYE -B "$FW_OUT" build`. Collect one full serial log per application and revision on the same board. Execute the Python workloads in RAM. Use `python tools/tests/vision_operators/report.py FILTER native.log firmware.log` with additional logs for other builds. The report compares each pixel buffer CRC including the warmup and prints the median of five timed calls in microseconds for each log, in argument order. The optional last field of each firmware sample measures the change in free GC bytes before collection.

## Filters

Run `filters.py`. The 159×120 in-place checks cover grayscale and RGB565 mean, signed horizontal Sobel convolution with saturation, Gaussian filtering and erosion. Cases 4–9 cover grayscale Canny on a ramp, black, thresholds 0/0 and 255/255, a step and a mixed pattern. Add `-D OP_TRACE=ON` to the native build for CANNY records of smoothing, gradient and suppression times in microseconds. Timing probes change only generated copies. Use ordinary builds to measure speedups.

## Drawing

Run `drawing.py` and compare with `report.py DRAW`. Each 127×55 grayscale and RGB565 image starts white. Cases 0–4 draw reversed horizontal, vertical and diagonal lines, an outline and a filled circle. Cases 5–9 clear through grayscale masks with values 127, 128, alternating bits, runs of 48 pixels and mixed values. The native test checks the masked output byte by byte. Firmware samples include the GC delta around each call, excluding the checksum and printing.

## Detection

Run `python fixtures.py "$OUT/detection_run.py"` here and send the generated file to firmware. Do not run the template directly. Use `report.py DETECT` for QR, Tag16h5 without pose, EAN-13 and a pair of rectangles (0–3), each blank or positive (0–1). Both programs validate count, payload or ID and unchanged input. The checksum includes input bytes and ordered boxes as little-endian 16-bit coordinates. Match the workspace size across builds because it can affect search cost and result order.

Native `OP_TRACE` adds DET_STAGE records with kind, positive flag, sample, setup, search and reservation microseconds, then callback count. For binding probes add `-D CMAKE_PROJECT_INCLUDE="$PWD/tools/tests/vision_operators/firmware.cmake"` to the firmware build from the repository root. BOX records give kind, Libs call including cleanup, and Python result construction in microseconds. Probe printing affects the outer timer. Use plain builds for end-to-end timings. Clear CMAKE_PROJECT_INCLUDE for subsequent builds.

## Compiled entry points

Use the firmware build's compile command for `modules/py_image.c` in its build directory. Remove `-c` and the object output pair and append `-E -fdirectives-only -P -o bindings.i` to select the board's registration branches. Save `nm -g --defined-only` output for the default and candidate Libs archives. Run `python inventory.py bindings.i default.txt candidate.txt > inventory.csv` per board. This covers the public C list, Image and histogram methods and image module registrations. Aliases share a callable. The stub column checks explicit declarations only. An unavailable placeholder or absent entry cannot be counted as active. Compiled symbols do not establish runtime dispatch.

## Geometry and transfers

Run `geometry.py` and compare with `report.py GEOM`. The 128×64 gray and RGB565 cases cover nearest 0.5× and 0.75×, AREA 0.5×, bilinear 0.75× and nearest 1.25×. The native destination has a guard byte. With AHB GDMA, TRANSFER logs internal DMA-capable bytes, sample, memcpy and GDMA microseconds including completion. Each transfer is verified. Allocation and driver setup are outside timing. Results do not cover PSRAM or asynchronous overlap.

## Color conversion

Run `colors.py` with `report.py COLOR`. Cases 0–3 cover full BGGR, a one-pixel inset, and two explicit RGB565 palettes at 319 and 320 pixels per row. Only the full Bayer transform allocates an output. Check that firmware rejects its unsupported edge reuse request. The two palette methods use caller-owned tables, not disabled presets. The native test checks every table lookup and a guard byte.

## Template matching

Run `search.py` with `report.py SEARCH`. Cases 0–3 use exhaustive steps 1 and 2, two equal peaks and diamond search. Check widths 15, 16 and 17. For the optional vector test enable `CONFIG_ESP_VISION_LIBS_TEMPLATE_PIE` in a separate supported build. With OP_TRACE the native test checks DOT counts for each sample. With the firmware probe above, TEMPLATE reports actual dot calls and elapsed microseconds before printing. Only exhaustive width 16 should use PIE. Compare output checksums across all builds. The Python public method returns the rectangle, so the correlation check runs in Libs.

## Resource snapshots

Run `resources.py`. Both applications verify 1,000 YUYV-to-RGB565 conversions after warmup against the same known pixels. Match REPEATED count and CRC. The native record also gives internal and PSRAM workspace high-water bytes. RESOURCE shows free and largest blocks before allocation, after warmup, at the end and after release. The last native value is minimum remaining task stack. Firmware reports GC free space and current stack use when available (−1 otherwise). These stack measurements have different meanings. To change iterations use `-D OP_LOOPS=1000` and prepend `LOOPS = 1000` to the device script.

## Query timing

Run `python query_report.py native.log` on each build. Four view or workspace queries run in batches of 16, 64 and 256. Each batch size has three warmups and 100 measured samples. The report prints name, batch size, whether a tick boundary was crossed, sample count and P50/P95 cycles per call including loop overhead. Use the same core and clock configuration. A tick crossing alone cannot identify an interrupt source.

## Layout and allocation tails

Run `tails.py` on plain firmware. Kinds 0–6 cover a +2-byte GRAY8 source converted into RGB565, 160×48 binary copy, 7×1 in-place packing, aligned and shifted 7×1 copies, and 321×48 YVYU luma with a fresh or reused destination. TAIL records kind, collect-before-call flag, repetitions, source address, normalized CRC, mean, P50, P95 and maximum microseconds. Compare addresses and CRCs before comparing builds. Each case checks guards and reference pixels. Collection is outside the timer and changes cache conditions. The flag does not indicate whether collection occurred inside a call. For longer runs prepend `SAMPLES = 300`.

## Published benchmarks

Use `python benchmarks.py --p4x-eye p4.log --s3-eye s3.log --s31-mosaico s31.log` with complete standalone diagnostic logs from vision_libs_p4_accel (P4 and S31) and [vision_libs_s3_cp3](../vision_libs_s3_cp3/README.md) (S3 DI, `VISION_S3_INVERT=ON` with `sdkconfig.cp3` and `sdkconfig.invert`). DI measures 100 paired calls with a 319-byte GRAY8 row stride and a separate bitmap output. The D case uses a 336-byte stride even with `VISION_S3_PACK_BENCHMARK=ON`. Keep the regular 30-sample D build for production_report.py. Omitting a board labels its rows missing. The report compares the two published tables and prints published speedup, observed C and candidate P50 in microseconds, observed ratio and sample count. A count match alone does not establish matching build, input or memory configuration. Check these separately and report production firmware measurements independently.

## Boot evidence

Capture the ROM reset line through application entry and any subsequent reset. Run `python startup.py boot1.log boot2.log`. Missing headers or entry records and detected faults cause nonzero exit even if a later boot succeeds. A missing entry record cannot establish where execution stopped. Retain raw logs and matching ELF files. USB resets and power cycles must be analyzed separately.
