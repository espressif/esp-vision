# Paired image operator checks

From the repository root build the native application using `idf.py -C tools/tests/vision_operators -B "$OUT" -D IDF_TARGET=esp32p4 -D SDKCONFIG="$OUT/sdkconfig" app`. Use an external build directory. Build the firmware separately with `idf.py --board ESP32_P4X_EYE -B "$FW_OUT" build`. Collect one full serial log per application and revision on the same board. Execute the Python workloads in RAM. Use `python tools/tests/vision_operators/report.py FILTER native.log firmware.log` with additional logs for other builds. The report compares each pixel buffer CRC including the warmup and prints the median of five timed calls in microseconds for each log, in argument order. The optional last field of each firmware sample measures the change in free GC bytes before collection.

## Filters

Run `filters.py`. The 159×120 in-place checks cover grayscale and RGB565 mean, signed horizontal Sobel convolution with saturation, Gaussian filtering and erosion. Cases 4–9 cover grayscale Canny on a ramp, black, thresholds 0/0 and 255/255, a step and a mixed pattern. Add `-D OP_TRACE=ON` to the native build for CANNY records of smoothing, gradient and suppression times in microseconds. Timing probes change only generated copies. Use ordinary builds to measure speedups.

## Drawing

Run `drawing.py` and compare with `report.py DRAW`. Each 127×55 grayscale and RGB565 image starts white. Cases 0–4 draw reversed horizontal, vertical and diagonal lines, an outline and a filled circle. Cases 5–9 clear through grayscale masks with values 127, 128, alternating bits, runs of 48 pixels and mixed values. The native test checks the masked output byte by byte. Firmware samples include the GC delta around each call, excluding the checksum and printing.
