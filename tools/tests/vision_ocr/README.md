# PP-OCRv6 recognition smoke test on ESP32-P4X-EYE

Use ESP-IDF 5.5 with PSRAM. From the repository root, build the two applications in separate external build directories.

```sh
idf.py -C tools/tests/vision_ocr -B "$OUT/native" -D IDF_TARGET=esp32p4 -D SDKCONFIG="$OUT/native/sdkconfig" app
idf.py --board ESP32_P4X_EYE -B "$OUT/firmware" build
python tools/tests/vision_ocr/prepare.py /flash/pp_ocr_v6_rec_s8.espdl > "$OUT/ocr.py"
python tools/tests/vision_ocr/report.py "$OUT/native.log" "$OUT/firmware.log"
```

Before running the report, capture one complete run of each application on the same board. Check the application partition and preserve the existing flash contents before switching applications. Libs embeds the recognition model and dictionary from `models/pp_ocr_v6`. For the firmware run, supply the same model at the path given to `prepare.py` and execute the generated script in RAM. It embeds the dictionary and imports the preparation and decoding logic from the example at generation time.

Both paths use a blank line and a synthetic ESP32 line at 320×48 RGB565. The report checks input and raw output CRCs, output size, text bytes and confidence within 0.0001. The firmware also checks rotated and padded crops against the example. An undersized output or dictionary must fail before a subsequent valid call succeeds.

Each case has a warmup and three samples. The two timing columns show nearest-rank P50 and P95 in microseconds. With three samples P95 is the maximum. Compare firmware `predict+decode` with `recognize_ctc` on the same prepared line. Libs `run_raw` copies logits and omits decoding, while `run` returns text and confidence. Native fixture drawing and Python cropping measure different work. The final two firmware fields record the decrease in free GC bytes across each path before collection. HEAP records sample free bytes and the largest block for internal RAM and PSRAM, plus native stack headroom or firmware free GC bytes. These snapshots do not measure peak allocations.

For single-caller diagnostics add `-D OCR_TRACE=ON` to the native build, `-D CMAKE_PROJECT_INCLUDE="$PWD/tools/tests/vision_ocr/firmware.cmake"` to the firmware build and `--trace` to the generator. Only build copies are instrumented. STAGE reports the path, preprocessing, backend execution, logits copy, Python bytes or text tuple creation, CTC including scoring, scoring alone (all in microseconds), and remaining stack high-water mark in bytes. SCORE reports just Python confidence scoring. Use ordinary builds without these options for end-to-end measurements because printing perturbs timing. Clear the cached options when reusing build directories.
