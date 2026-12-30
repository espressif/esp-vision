# Grayscale statistics smoke test

Build the standalone ESP-IDF application with `idf.py -C tools/tests/vision_statistics -B "$OUT" -D IDF_TARGET=esp32p4 -D SDKCONFIG="$OUT/sdkconfig" app`. Use the same P4X-EYE to run `python_stats.py` in RAM on ESP-VISION firmware. Collect one device log per application, then run `python tools/tests/vision_statistics/report.py "$NATIVE_LOG" "$PYTHON_LOG"`. Additional logs can be supplied to compare revisions.

Each group uses 319×240 grayscale pixels with black, white, alternating black and white or a repeating ramp, and 256 or 17 bins. Both applications reject an empty ROI, verify normalization and compare all eight direct statistics to a reduction of the histogram. The report checks input and equalized CRCs, mean and regression validity. The native image starts one byte into a PSRAM allocation.

After one warmup the report shows medians of five calls in microseconds. Columns after the log name, pattern and bin count are histogram, counting inside histogram, standalone reduction, direct statistics, regression, equalization, counting inside equalization and the remainder of equalization (including mapping and API overhead). Only the standalone build wraps the counter. A dash means the stage was not instrumented.

For a diagnostic run only, build with `-D STATISTICS_TRACE=ON`. The report appends the least-squares threshold scan including moment accumulation and the grayscale lookup loop including row polling, both in microseconds. The build copies retain the native sources' compile definitions and forced includes. Compare total times in ordinary builds.
