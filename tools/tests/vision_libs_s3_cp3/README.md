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

## Standalone Libs A/B and dispatch checks

The optional suite links the public Libs APIs on the ESP32-S3-EYE with octal PSRAM. The baseline A runs C. Candidate B enables the bitwise, pixel, morphology and median PIE switches. The public inversion path stays in C for both builds. The raw inversion kernel in the admission test has a separate purpose. The device must run the same IDF release, clock configuration and main task affinity for all captures.

Build from the repository root with the environment above. Each build needs its own sdkconfig and output directory. The examples only build application binaries.

```sh
suite=tools/tests/vision_libs_s3_cp3
root="$ESP_VISION_WORK_DIR/s3-native"
mkdir -p "$root/runs"
for mode in A B D DX DY DE DI DJ MA DM; do
    defaults="sdkconfig.defaults;sdkconfig.psram;sdkconfig.ab"
    if [ "$mode" != A ] && [ "$mode" != MA ]; then defaults="$defaults;sdkconfig.cp3"; fi
    case "$mode" in
        A|B) option=TRACE=OFF ;;
        MA|DM) option=MASK=ON ;;
        D)   option=TRACE=ON ;;
        DX)  option=WORKSPACE=ON ;;
        DY)  option=DECODE=ON ;;
        DE)  option=EXTRA=ON ;;
        DJ)  option=JPEG=ON ;;
        DI)  option=INVERT=ON; defaults="$defaults;sdkconfig.invert" ;;
    esac
    out="$root/$mode"
    idf.py -C "$suite" -B "$out" -DIDF_TARGET=esp32s3 -DSDKCONFIG="$out/sdkconfig" \
        -DSDKCONFIG_DEFAULTS="$defaults" -DVISION_S3_AB=ON "-DVISION_S3_$option" app || break
done
```

Use a reserved board with a verified partition map and a restorable original application. Capture one boot per file over USB Serial/JTAG, starting before the five-second console delay ends and continuing through `S3_AB_PASS`. Keep the installed bootloader and partition table. A and B take about 45 seconds per boot. D takes about 140 seconds. Include the entire SW and HELP sections in D, even after `VISION_LIBS_S3_CP3_PASS`. The latter covers only kernel admission. A watchdog report invalidates a capture.

| Build | Logs under runs | Evidence |
| --- | --- | --- |
| A, B, B, A | NA1.log, NB1.log, NB2.log, NA2.log | Two boots per uninstrumented configuration, always arm 0 |
| D | ND.log | Alternating forced C and enabled CP3 arms, kernel counters, both cores, DMA, 57 software cases, 14 helper queries |
| DX | NDX.log | In-place GRAY8 median and opening after 16 allocation perturbations in both internal and external RAM, including lazy 480-byte opening reservations |
| DY | NDY.log | JPEG to GRAY8 followed by RGB565 conversion, recording intermediate allocation and transform addresses after each heap perturbation |
| DE | NDE.log | White clear, lossless PGM decode and template matching at a known location, each checked against an independent expected result |
| DI | NDI.log | Optional public image inversion in both formats with aligned and shifted buffers (equal offsets of two bytes leave one fewer 16-byte block per frame), plus separate and in-place tight-stride bitmap cases at widths 159, 319 and 321. Uses 100 timed calls per arm and independent byte-level checks |
| DJ | NDJ.log | Both fixed-buffer JPEG APIs with GRAY8 and RGB565 inputs, software backend counts, byte-equivalence, decoder-independent JPEG structure validation and capacity checks |
| MA, DM | NMA.log, NDM.log | In-place GRAY8 median, erode, dilate, open, close, top hat and black hat with six stripe widths and one shifted stripe case |

```sh
python "$suite/production_report.py" --builds "$root" --runs "$root/runs" \
    --workspace DX --decode-alignment --extra --invert --jpeg --output "$root/report"
python "$suite/mask_report.py" --builds "$root" --runs "$root/runs" --output "$root/report"
```

The report verifies the ELF SHA-256 against the application descriptor and console, compares sdkconfig values, checks every case key and expected kernel mask, recounts calls and blocks, checks output hashes across builds and requires intact guards and zero net heap loss. For repeated experiments, `--candidate B3 --trace D4` selects build directories B3 and D4 and trace log ND4.log while preserving the four A/B filenames. With separate build names, `--compare-original` also records the original B and D builds using NB0.log and ND.log. Add `--original-aligned-only` if the original ND.log predates the shifted-row bitmap path. This affects only the original trace. The optional `--previous-workspaces` accepts historical 64-row DX builds without the lazy allocation probe.

The mask suite uses alternating runs of 1, 8, 15, 16, 32 and 80 pixels with odd-numbered runs enabled. The shifted 16-pixel case offsets each transition by one pixel. MA is the compiled software baseline. DM records a forced C arm and a CP3-enabled arm. The forced C arm retains dispatch probes, so compare DM with MA when measuring fallback overhead. For a previous and a current diagnostic build, use `mask_report.py --before DM0 --after DM5` with NDM0.log and NDM5.log. The report checks all 49 inputs against an independent host filter and reports both the change relative to MA and the change across diagnostics.

### Reading results

- Each API case runs three warm-ups followed by 30 timed calls (100 for DI). The first warm-up is reported separately as `cold`. Five `soak.*` cases add 1,000 checked calls per arm after timing. The timed region covers the API call. Input restoration, byte comparison, guard checks and scheduler delays are outside the timer.
- Inputs normally use 160×48 pixels in PSRAM. The primary and secondary buffers use byte patterns `37*i + 53` and `71*i + 97` modulo 256. The sparse morphology cases zero values below 128. The `scalar.*` cases use a transformed 1×1 image operand. The color resize and transform cases use unit scale. The 320×240 fill cases draw a 160×48 rectangle.
- `native.csv` reports the mean of each arm's two boot-level nearest-rank P50 and P95 values in microseconds. Positive gain means less time in B. The spread is the larger quantile divided by the smaller, minus one, expressed as a percentage. Review flags identify CP3 P50 gains below 10%, CPU slowdowns over 5% or P95 slowdowns over 5%. Assess partial row coverage separately.
- Only the trace builds count completed assembly calls. The C arm disables task admission and the bitwise front end. A and B carry zero counters by construction. The trace counts include soak calls and exclude warm-ups. Offset 2 can leave the second pass of a hat operation aligned. For tight odd bitmap inputs at widths 159, 319 and 321 with an aligned base, all 48 rows must enter CP3. The verifier counts complete aligned 16-pixel spans per row, including the effect of any scalar prefix. The in-place check preserves unused bits, row padding and the bytes after the compacted output. JPEG software decode can leave the intermediate at an eight-byte offset, preventing the subsequent color conversion from using CP3.
- `measurements.csv` preserves all raw API summaries. Workspace high-water marks are per context. Heap minima span the measurement loop, including both arms in D. `sw.csv` and `help.csv` describe software controls in the same binary. An oracle of -1 indicates equivalence and guard checks only. HELP records nanoseconds per call across batches of 64. Kernel and DMA samples use CPU cycles. DMA measures the standalone driver and does not establish public Libs dispatch.
- DJ wraps the software JPEG encoder. Every successful call through either public API must reach it exactly once with zero CP3 calls. Short buffers of 1 byte, 64 bytes and one byte below the encoded size must return BUFFER_TOO_SMALL and clear both lengths. Partial writes are allowed inside the declared capacity. The zero-capacity case must clear both lengths without calling the backend. Invalid quality must leave both lengths unchanged. Each pair uses an output shifted by one byte, and the guards include the entire storage beyond the short capacity.

### Comparing trial builds

The optional `-DVISION_S3_GRAY=ON` diagnostic isolates a GRAY8 source shifted by two bytes and an aligned RGB565 destination. Build this option with `-DVISION_S3_AB=ON` using A defaults in GA and B defaults in the two revisions under test, e.g. G5 and G6. Each image measures convert, nearest resize and unit-scale transform with 300 samples after three warm-ups. A test-only wrapper checks for any CP3 color kernel calls in builds with pixel PIE enabled. The host requires identical pixel addresses on all three images.

Use `candidate_report.py` for an additional boot of a candidate revision after the A/B suite. For example, the following command checks NB6.log against the earlier B5 runs NB1.log and NB2.log and checks the targeted NGA.log, NG5.log and NG6.log captures. Omit `--trial` or `--gray` to evaluate a single part. A single trial boot screens for regressions. Repeat the full four-boot comparison to qualify a changed production configuration.

```sh
python "$suite/candidate_report.py" --builds "$root" --runs "$root/runs" \
    --candidate B5 --trial B6 --gray GA G5 G6 --output "$root/report"
```

The pixel checks cover all 256 luma values for packed YUV422. In the diagnostic operator run, YUYV and YVYU to GRAY8 use bit 19 for complete 16-pixel blocks on aligned rows. The +2 byte offset cases must stay scalar. Run both the target kernel test and the dispatch checks. The host test in `vision_libs_s2/s3_yuv_gray.c` substitutes a scalar kernel to check guards, strides and tails independently.
