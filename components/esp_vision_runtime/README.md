# ESP-VISION Runtime

[中文说明](README.zh_CN.md) · [All-in-one example](examples/all_in_one/README.md) · [API reference](https://docs.espressif.com/projects/esp-vision/en/latest/esp32p4/native-framework/runtime/reference.html)

`esp_vision_runtime` is an optional asynchronous inference scheduler for ESP-IDF applications built on `esp_vision_libs`. A camera application can keep acquiring frames while a FreeRTOS worker runs detection, then apply a second model to selected regions. The goal is to let applications control which frames matter, how much memory to reserve and when to reuse buffers without writing a new scheduler for each model.

## When to add Runtime to Libs

[ESP Vision Libs](https://docs.espressif.com/projects/esp-vision/en/latest/esp32p4/native-framework/libs/index.html) provides synchronous image operations, inference and tracking. Runtime calls those APIs on one worker per instance. Applications that already schedule their own work can call Libs directly. The ESP-VISION MicroPython firmware is one example of this approach. It calls Libs directly through Python bindings for interactive prototyping.

| Application need | Runtime API and behavior |
| --- | --- |
| Inspect every accepted item | `esp_vision_runtime_submit()` queues a job with a request ID and a caller cookie. Handle backpressure when the queue or result slots fill. |
| Keep a live preview current | `esp_vision_runtime_offer()` keeps one pending frame. A newer frame replaces the waiting one and releases its input. A running model call finishes normally. |
| Detect, then classify or track | Build a plan with a root model and follow-up stages that select regions from earlier detections. Bound the number of targets and model calls. |
| Switch models or data sources | Stop the current plan, select another and restart. A new epoch rejects frames from the previous source. Dispatch results on the application's own task. |

## Install and configure

Once the Runtime version is published, declare its dependency in `main/idf_component.yml`:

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

## Performance and memory

### Per-frame C loop and latest-frame scheduling

In a host test of the C scheduler, four distinguishable 4×4 GRAY8 inputs arrived before the worker could run. Each path used the same single-stage C test callback. The queue and completion pool each had four slots.

| Input policy | Model calls | Frames processed | Inputs returned |
| --- | ---: | --- | ---: |
| Direct synchronous C loop | 4 | 1, 2, 3, 4 | 4 |
| Runtime `submit` | 4 | 1, 2, 3, 4 | 4 |
| Runtime `offer` | 1 | 4 | 4 |

The latest-frame policy avoided **75% of model calls** in this burst by dropping three stale inputs. Use it only when those intermediate results can be discarded. With a worker that keeps up, all four frames may run. This test counted work and buffer returns. It measured neither inference latency nor device FPS. Individual operators use the same Libs backends as a direct C call.

### Sizing one instance

| Resource | Limit or allocation |
| --- | --- |
| FreeRTOS worker | One task with an 8 KiB stack in internal RAM |
| Models and execution plan | Up to 16 registered models, 8 stages per plan and 64 model calls per input |
| Queued jobs and completions | `1 ≤ queue_depth ≤ completion_count ≤ 64`, plus one pending latest frame |
| Result payloads and model state | `completion_count × result_bytes + 2 × state_bytes` reserved at creation, plus call records and queue metadata |

The [all-in-one example](examples/all_in_one/README.md) reserves four 128 KiB result blocks and two 16 KiB state buffers, or **544 KiB** before the worker stack, metadata, model arenas and input images. Size these buffers for the largest result and state your plan needs. For live video, measure capture-to-result latency and count replaced frames alongside throughput.
