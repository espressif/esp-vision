# Native ESP-IDF all-in-one runtime example

[中文说明](README.zh_CN.md)

This ESP32-P4 C/C++ application demonstrates the `esp_vision_runtime` component with ESP-DL and TensorFlow Lite Micro models. It uses synthetic 160×120 RGB565 frames and zero-valued TFLite tensors with model-specific shape and quantization. The example validates execution and input ownership; recognition accuracy and camera capture require separate validation.

The default image embeds face, pedestrian, sine and person assets. Two rounds run three submitted jobs per model, and image models also run three offered frames. Model switching covers image-to-image, tensor-to-tensor and ESP-DL-to-TFLite combinations. Both models are loaded in IDLE. Each switch waits for the current submitted job, stops the active plan and starts the next plan. `STALE_OFFER_PASS` confirms that an offer using the previous binding, and an old source frame tagged with that binding offered to the active epoch, both return `NOT_READY`. The application checks that it still owns the frame and no release callback ran. The new plan then processes a frame. Missing model pairs are reported by the final coverage fields.

When two typed-result image profiles are selected, a two-stage plan also runs a fixed central ROI through the second real model. The fixed selector works even with no synthetic first-stage detections; `ROI_PIPELINE_PASS` proves cropped execution and two stage completions, not detection accuracy. The final `roi_pipeline` field records this coverage.

OCR detection requests all regions fitting its existing result slot, rather than deliberately selecting top-1 and then failing its own truncation check. Actual capacity truncation remains a failure; stage diagnostics include the returned count, bytes and capacity.

The application reads model files through an application-owned, read-only ROM VFS at `/models`. The adapter opens these files using ordinary IDF `fopen` and owns its aligned model copy. This example does not mount, format or access FAT/SD. TFLite input shape, dtype and quantization are obtained using the public FlatBuffer schema before loading the runtime model; the parser buffer is then released.

## Build

Use ESP-IDF 5.5.x and an ESP32-P4 board with PSRAM. The defaults describe P4X-EYE with 16 MiB flash, USB Serial/JTAG application console and minimum chip revision 3.1. The factory partition remains 7 MiB at `0x10000`, with `ffat` retained at `0x710000` (size `0x8F0000`). The example never opens that partition. Adapt board settings explicitly for other hardware; do not enlarge the app partition over existing data.

From this directory in the ESP-VISION checkout, the build selects the adjacent Runtime and Libs source components and uses the repository model directory:

```sh
export ESP_VISION_WORK_DIR=/your/writable/esp-vision-work
mkdir -p "$ESP_VISION_WORK_DIR/tmp"
export TMPDIR="$ESP_VISION_WORK_DIR/tmp" TMP="$ESP_VISION_WORK_DIR/tmp" TEMP="$ESP_VISION_WORK_DIR/tmp"
idf.py -B "$ESP_VISION_WORK_DIR/native-all-in-one" -DIDF_TARGET=esp32p4 build
```

Set `ESP_VISION_MODELS_DIR` to the model asset directory for an external copy. For an external copy using unpublished components, expand the Runtime dependency in `main/idf_component.yml` to a version plus an `override_path` pointing at the local Runtime, and add a matching Libs dependency with `override_path` and `require: "no"`. The application owns the ROM VFS and uses the public FlatBuffer schema to read input metadata.

Use `menuconfig` in the same build directory to select **Native runtime all-in-one** settings. The default selection is `face,pedestrian,sine,person`, with strict resource checks enabled. Case names are comma-separated without spaces; an empty string discovers all cases. Missing assets produce `SKIP`; strict mode also produces `FAIL` before creating the Runtime. Non-strict missing assets yield final `PARTIAL`. Empty/corrupt/unreadable assets, metadata errors, failed loading, inference failures or truncated outputs always fail; they are never treated as missing-resource skips.

Available cases: `face`, `cat`, `cat_dog`, `dog`, `hand`, `hardhat`, `pedestrian`, `yolo`, `pose`, `raw`, `track`, `ocr_det`, `ocr_rec`, `sine`, `person`, `imagenet`. `raw` shares the YOLO asset; `track` uses template/search/head and seeds both independent jobs and its continuous binding. For ImageNet, provide a matching P4 model at `imagenet/imagenet_cls_mobilenetv2_s8_v1.espdl` under the application asset directory and enable `NATIVE_EMBED_IMAGENET`, or supply it through another application VFS.

Embedding and selection are separate settings: enabling an embedding option makes files available, while the case string selects execution. Disable unused default asset options to make space for a larger family. Approximate model bytes, before code/rodata/alignment:

| Embedding group | Bytes |
| --- | ---: |
| Default face/pedestrian/sine/person | 1,234,176 |
| Additional Pico exports | 2,644,176 |
| YOLO11 / raw | 2,861,408 |
| Pose | 3,128,144 |
| NanoTrack three graphs | 897,920 |
| OCR DET/REC/dictionary | 1,944,056 |
| All bundled groups combined | 12,709,880 |

All groups cannot fit the 7 MiB app partition. Configure and test groups separately, e.g. `track,sine,person` with NanoTrack enabled, or `yolo` / `raw` in separate runs with YOLO enabled and unused defaults disabled. The normal IDF size check must reject oversized images; increasing the partition is not the solution for an already provisioned board. A custom `CONFIG_NATIVE_ASSET_DIR` requires the application to mount a real VFS there before preflight; the sample only provides `/models`.

For an application-only flash on ESP32-P4, match the installed bootloader’s L2 cache size and cache line size in the application’s ESP-IDF configuration. The cache reservation determines where usable internal instruction RAM begins. A bootloader configured for 256 KiB reserves the range below `0x4ff40000` in the L2 address space. Check the application entry and IRAM segment addresses with `esptool image_info` before flashing.

## Lifecycle and results

Four preallocated 38,400-byte input blocks are reused. Failed admission retains input ownership in the application; successful admission returns a block only through its release callback. Each block carries its tensor descriptors for the entire borrow. Completion output views are consumed synchronously in `dispatch`; no result pointer survives the callback. Model configuration is copied at registration. `stop()` synchronously ends the run and returns inputs before unload/unregister. `close()` returns CLOSED; remaining JOB results are dispatched before `destroy()`, input-pool release and VFS removal.

Callbacks check statuses, stage counts, truncation, tensor bounds and recent duplicate terminal IDs. Output logs contain actual adapter result kinds/counts/byte sizes, sample detections and the first float of float tensors. `CASE_PASS`, `MANUAL_PASS`, `SWITCH_PASS`, `RUNTIME_CLOSED accepted=… released=…` and final `ALL_IN_ONE_DONE` report explicit coverage. Expected default final fields are `status=PASS`, `selected=4`, `skipped=0`, `image_switch=1`, `tensor_switch=1`, `backend_switch=1`, `hardware_camera=0`. A build alone does not establish those runtime results.

JOB result waits have a 30-second deadline. Start, stop and close are synchronous. On failure the application stops, closes, dispatches remaining results and destroys the Runtime. Stop waits for a running backend and input-source cleanup; it does not pause or forcibly interrupt inference. Applications must define recovery for a permanently blocked backend or driver.

```mermaid
stateDiagram-v2
    [*] --> IDLE: create
    IDLE --> RUNNING: start
    RUNNING --> IDLE: stop
    IDLE --> CLOSED: close
    CLOSED --> [*]: dispatch results; destroy
```

```mermaid
flowchart LR
    APP["C++ app_main: finite cases and switches"] -->|register / load / unload| WORKER["FreeRTOS worker"]
    APP -->|submit / start / offer / stop| CORE["Pure C runtime: plans, queues, epochs"]
    POOL["Application input pool: RGB565 or tensors"] -->|successful admission transfers borrow| CORE
    WORKER -->|step: one operation at a time| CORE
    CORE -->|native model operations| MODEL["Built-in ESP-DL / TFLite adapters"]
    MODEL -->|fopen / read / close| VFS["Read-only ROM VFS /models"]
    MODEL --> LIBS["Libs public synchronous C ABI"]
    LIBS --> BACKEND["ESP-DL / TensorFlow Lite Micro"]
    CORE -->|release callback after last read| POOL
    APP -->|dispatch on app task| RESULTS["Borrowed completion views"]
    CORE --> RESULTS
```

`main.cpp` owns the finite business flow and pool; `tensor_metadata.cpp` parses the public model schema; `rom_vfs.c` is the storage provider. No simulated inference adapter is included. Hardware execution/accuracy claims require matching board logs; compiling this example is only compilation evidence.

Hardware validation is specific to a build and selected cases: the default four-model set and every optional group require their own matching device logs. No optional family is qualified merely because its case is present or its files can be embedded.

The default application console uses USB Serial/JTAG. Enable `NATIVE_USB_OTG_CONSOLE` to use the official `esp_tinyusb` CDC driver on the USB-OTG connector. That optional path waits up to 60 seconds for DTR before running and leaves CDC alive after the finite workload. Reopen the re-enumerated port when using it. No USB MSC or storage writes are enabled.

Polling yields for at least one FreeRTOS tick (`vTaskDelay(1)`), which is 10 ms at the default 100 Hz tick rate. This bounds polling cadence; it is not a CPU utilization claim.

The example reserves four 128 KiB result blocks so raw ESP-DL output cases can be selected without changing code. This reservation is additional to model arenas and input buffers; products should reduce completion/result/state budgets to their actual plans.

## Resource measurements on ESP32-P4

Enable `CONFIG_NATIVE_S0_BENCHMARK` in the example for a finite, instrumented run. The default smoke test remains unchanged when this option is off. Use the four default embedded models for fixed-rate input, simultaneous residency and switching between models, stop latency and input-release accounting. Record the console from `S0_IDENTITY` through `S0_DONE`. An incomplete overlap sample does not establish stop latency during execution. Heap tracing is a separate diagnostic run.

For app-only tests with the P4X-EYE firmware bootloader, match its 256 KiB L2 cache and 128-byte cache lines. The queued stop case prepares three synthetic inputs before the first inference. After backend entry it submits two FIFO requests and offers the latest frame. A sample counts only if the stop request falls inside that same invocation.

For a full P4X-EYE pair, run this from the example directory in each checkout after setting the work directory as above. Use a fresh build directory and sdkconfig for each arm. The preset selects the 64-bit microsecond counter, 20 warmups, 200 steady samples, 100 lifecycle cycles and 100 attempts per stop scenario. It also requests 40 frames at 5 Hz, 100 switch rounds and 100 samples per callback scenario. Check actual overlap coverage in the comparison report.

```sh
idf.py -B "$ESP_VISION_WORK_DIR/s0-full" -DIDF_TARGET=esp32p4 \
    -DSDKCONFIG="$ESP_VISION_WORK_DIR/s0-full/sdkconfig" \
    -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.s0-full" build
```

In the source repository, use `python tools/ci/compare_runtime_resources.py baseline.json candidate.json --output comparison.json`. The tool documents the manifest fields and requires paired captures on the same device. A reduced sample count is useful for debugging but cannot establish a resource comparison. The comparison policy is specific to this benchmark.
