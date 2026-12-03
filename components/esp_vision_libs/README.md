# ESP Vision Libs

`esp_vision_libs` provides synchronous image processing, inference and tracking through a C ABI. Applications own input and output buffers. A context owns bounded internal RAM and PSRAM workspace and library resources. The public headers support C11 and C++17.

See the [API reference](https://docs.espressif.com/projects/esp-vision/en/latest/esp32p4/native-framework/libs/reference.html) for public declarations and availability gates. Function signatures and parameter descriptions are maintained in the headers. Libs has no frame-pool or executor API; those belong to the consumer/platform. See the [result publication rules](https://docs.espressif.com/projects/esp-vision/en/latest/esp32p4/native-framework/libs/usage.html).

[Image processing, codecs, and classical vision](docs/image-algorithms.md) · [Models and inference](docs/model-algorithms.md)

## Requirements

The component targets ESP32-P4, ESP32-S3 and ESP32-S31. Use ESP-IDF 5.5 or later for P4/S3; S31 requires an ESP-IDF release that supports that chip (the pinned ESP-DL dependency requires at least 6.0). Hardware validation currently covers P4X-EYE with ESP-IDF 5.5.4. Other target/version combinations require their own application validation.

Image processing is enabled by default. Enable optional backends in menuconfig:

| Option | Capability |
| --- | --- |
| `ESP_VISION_LIBS_IMAGE` | Pixels, transforms, filters, drawing and statistics |
| `ESP_VISION_LIBS_FEATURES` | Traditional features including blobs, lines, QR codes and AprilTags |
| `ESP_VISION_LIBS_CODEC` | In-memory image probing, decoding and encoding |
| `ESP_VISION_LIBS_BARCODE` | Code128 and EAN/UPC reading |
| `ESP_VISION_LIBS_TFLITE` | TFLite Micro raw inference and classification |
| `ESP_VISION_LIBS_ESPDL` | ESP-DL inference, detection, classification, pose and OCR |
| `ESP_VISION_LIBS_TRACKING` | NanoTrack, with ESP-DL enabled |
| `ESP_VISION_LIBS_PNG_DECODE` | PNG decode, with CODEC enabled; off by default |

Component Manager resolves ESP-DL 3.3.13 and TFLite Micro 1.3.7 as private dependencies when enabled. Run `idf.py update-dependencies` after disabling a previously resolved backend to refresh the lock file. Application code supplies model assets. Use `esp_vision_libs_get_capabilities()` to query the compiled operations. An enabled API returns `ESP_VISION_LIBS_UNSUPPORTED` for unsupported formats, models or execution modes.

PNG decode additionally resolves `espressif/libpng` 1.6.59~1 and `espressif/zlib` 1.4.0. The caller supplies the RGB background used for transparency. The decoder returns the PNG default image, including for APNG, and does not encode PNG. See [third-party notices](THIRD_PARTY_NOTICES.md) for distribution requirements.

Each inference model defaults to single-core execution. With ESP-DL on a dual-core ESP32-P4 or ESP32-S3 build, applications can select `ESP_VISION_LIBS_EXECUTION_AUTO` for eligible convolutions. Use `esp_vision_libs_model_supports_execution_mode()` to check the build, then call `esp_vision_libs_model_set_execution_mode()` between synchronous inference calls. AUTO leaves application task affinity and model ownership unchanged.

## Installation

For a published version in the `espressif` namespace, add the dependency from the application directory:

```sh
idf.py add-dependency "espressif/esp_vision_libs^0.1.0"
```

For an unpublished source or package candidate, copy the extracted component to `components/esp_vision_libs` in your application. A source checkout must initialize the ZXing submodule before packaging. The distribution archive contains the required ZXing sources and needs no Git checkout or files elsewhere in ESP-VISION.

Register the dependency in your application's component:

```cmake
idf_component_register(SRCS "main.c" INCLUDE_DIRS "." REQUIRES esp_vision_libs)
```

Include `esp_vision_libs/image/filter.h` for image operations. The complete C example creates a context, inverts a small GRAY8 image, checks the result and releases the context. Once the version is published, it can also be downloaded using the following command. [Image processing example](examples/image_processing/README.md)

```sh
idf.py create-project-from-example "espressif/esp_vision_libs=0.1.0:image_processing"
```

The commands above describe registry consumption; this source tree alone does not indicate that a version has been published.

The [C++ model inference example](examples/model_inference/README.md) embeds an application-supplied ESPDet model and demonstrates metadata, caller-owned raw outputs, typed detection and cleanup through the same public ABI. It has no Python or Runtime dependency.

## Loading models and selecting tasks

Raw inference and typed tasks use the same `esp_vision_libs_model_config_t`: set `backend`, `weights`, optional `labels` and `arena_limit_bytes`. The former model `family`, `assets` and `asset_count` fields have been removed. Pass preprocessing to `model_run_image` or to the caller-owned task configuration, rather than storing it in the model-load configuration.

Include the corresponding `task/classification.h`, `task/detection.h`, `task/pose.h` or `task/ocr.h` header, validate the task configuration against the loaded model, then run it with caller-owned output buffers. Ordinary tasks do not need separate persistent task objects. NanoTrack uses a stateful tracker with separate template, search and head model assets. OCR recognition supplies its dictionary through the task configuration, separately from model labels. [Model and task API](https://docs.espressif.com/projects/esp-vision/en/latest/esp32p4/native-framework/libs/usage.html)

Initialize model/tracker handles to NULL, pass their addresses to load/create and unload/destroy, and keep borrowed model bytes alive until release succeeds. Failed release preserves the handle. Release all child handles before destroying the context. C/C++ applications call these public APIs directly; Python object conversion and VM lifetime management belong to the firmware bindings.

## API and ownership

Image, inference and tracking calls finish in the caller's task. Explicit context budgets cover library-owned buffers. Some ESP-DL and ZXing allocations leave `accounting_complete` false. [API guide and headers](https://docs.espressif.com/projects/esp-vision/en/latest/esp32p4/native-framework/libs/usage.html)

Package changes are listed in [CHANGELOG.md](CHANGELOG.md). Original code uses [Apache-2.0](LICENSE); bundled third-party code retains the licenses and notices listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). [中文说明](README.zh_CN.md).

## Component documentation

See the [component guide](https://docs.espressif.com/projects/esp-vision/en/latest/esp32p4/native-framework/libs/index.html) and [API reference](https://docs.espressif.com/projects/esp-vision/en/latest/esp32p4/native-framework/libs/reference.html) in the ESP-VISION Programming Guide.
