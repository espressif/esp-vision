# ESP-VISION Runtime

[中文说明](README.zh_CN.md)

`esp_vision_runtime` is an optional asynchronous model/task consumer for native C/C++ ESP-IDF applications. Its C scheduler, FreeRTOS bridge and built-in model adapter use a single worker per instance and the synchronous public C APIs of `esp_vision_libs`. Python and direct Libs applications are independent consumers.

## Install and configure

Declare the Runtime dependency in `main/idf_component.yml`:

```yaml
dependencies:
  espressif/esp_vision_runtime: "^0.1.0"
```

For unpublished candidates, set `override_path` to the unpacked Runtime directory and override its private `espressif/esp_vision_libs` dependency with the matching unpacked Libs candidate. The example guide describes how to configure these overrides. Use an IDF release and backend versions supporting the selected ESP32-P4/S3/S31 target; the manifest requires IDF 5.5 or later.

Select required Libs features explicitly in the application's configuration. Runtime does not enable every backend automatically. ESP-DL profiles need `CONFIG_ESP_VISION_LIBS_ESPDL=y`; TFLite needs `CONFIG_ESP_VISION_LIBS_TFLITE=y`; NanoTrack additionally needs `CONFIG_ESP_VISION_LIBS_TRACKING=y`. Disabled built-in families return `ESP_VISION_RUN_UNSUPPORTED` before loading assets. Custom synchronous model operations can use the scheduling core without an inference backend.

## Run and switch

Include `esp_vision_runtime.h` for lifecycle/input/result APIs, `esp_vision_runtime_types.h` for data contracts, and `vision_models.h` for built-in profiles. The public headers do not expose Libs or backend types. The application supplies its mounted VFS, model files and input buffers. Register/load models in IDLE, start one plan, submit reliable jobs or offer the latest frame, and dispatch results from one application task. Switching uses `stop → configure/select → start` with a fresh epoch. Public states are IDLE, RUNNING and CLOSED; there is no pause/resume or per-job plan override.

Management operations execute serially on the worker and return synchronously. Submit/offer perform admission on the calling task. Cancellation takes effect between synchronous model operations. Stop rejects new input, waits for the current call and Runtime/source obligations, resets execution/tracking state and returns to IDLE. It retains loaded models and undispatched results; it does not wait for application result consumption. Close moves IDLE to CLOSED. Dispatch remaining results before destroy, and prevent concurrent API entry during destruction.

## Ownership and errors

Successful admission borrows input bytes, tensor descriptors and release context; rejection borrows nothing. Release runs exactly once outside locks and may occur before submit/offer returns. A replaced, unexecuted offer only releases its input. An executed offer produces a completion with `origin=ESP_VISION_COMPLETION_OFFER`; submitted jobs use `ESP_VISION_COMPLETION_SUBMIT` and their cookie. Completion `epoch` identifies the binding; `source_epoch` identifies input tied to a source and is zero for independent storage.

For strided images, `bytes` must cover `(height - 1) * stride` plus the final row's pixels; unused padding after that row is not required. RGB565 uses two bytes per pixel and grayscale uses one.

Release ends Runtime's borrow, not another LCD/DMA consumer's borrow. The final owner decides physical reuse after all readers finish. An asynchronous handoff must actually retain an independently progressing owner; obligations still owned by the source remain covered by `source.stop/quiescent`. Without a quiescent callback, source.stop must finish those obligations synchronously. A NULL release callback requires independently retained storage through stop, such as static data.

Dispatch callbacks execute on the application task outside locks. Results belong to Runtime until callback return; copy them inside the callback to retain them longer. Published records and tensor/text payloads are self-contained in the result slot. The core checks storage identity, capacity, kind, count and nested ranges; a malformed output is failed and its payload invalidated. These checks do not isolate arbitrary custom C code from memory corruption.

Custom `load` may return a partial instance on failure. Status-returning `unload(void **)` clears the instance only on success; errors retain responsibility for retry. Status-returning `reset` retains failed state in its arena. Failed state cleanup rejects further admission until stop succeeds; a failed stop keeps the draining resources, and another stop retries cleanup. `get_state` reports the last completed lifecycle operation. A failed load with retained resources requires unload before loading again. Failed destroy retains the Runtime so destroy can be retried. Never free assets or release contexts after a failed cleanup merely because an API returned.

## Models and integration

Built-in profiles cover ESPDet, pedestrian/PicoDet, YOLO11, COCO17 pose, ImageNet classification, raw ESP-DL image inference, raw TFLite tensors, OCR detection/recognition and NanoTrack. Runtime projects its business profile onto task-neutral Libs model loading and per-call task configurations; preprocessing and algorithms remain in Libs. Native FILE templates are read when tracking is initialized, through the application C filesystem and optional IO hooks. Search/head and other borrowed assets remain alive until their Libs handles are destroyed. Continuous and one-shot tracking use independent state and require fresh seeds after restart.

The component example [examples/all_in_one](examples/all_in_one/README.md) uses the real built-in adapters with synthetic inputs, an application input pool and read-only ROM VFS; it does not require SD. `tools/ci/build_vision_component_consumer.py --profile runtime` installs actual component archives into an external C11/C++17 application. `--profile all-in-one` builds the existing P4 model example from those archives. Building proves integration only; hardware and model/accuracy coverage require matching execution evidence.

## Component documentation

See the [component guide](https://docs.espressif.com/projects/esp-vision/en/latest/esp32p4/native-framework/runtime/index.html) and [API reference](https://docs.espressif.com/projects/esp-vision/en/latest/esp32p4/native-framework/runtime/reference.html) in the ESP-VISION Programming Guide.
