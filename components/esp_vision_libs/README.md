# ESP Vision Libs

**From Pixels to Perception**

[中文说明](README.zh_CN.md) · [Image processing and codecs](docs/image-algorithms.md) · [Models and inference](docs/model-algorithms.md)

ESP Vision Libs is an **all-in-one, high-performance embedded vision AI library** for ESP32-P4, ESP32-S3 and ESP32-S31. It brings image processing, classical computer vision, deep learning inference and object tracking together in one standalone ESP-IDF component, `esp_vision_libs`.

C11 and C++17 applications use the same synchronous C API across chips and retain control over buffers and frame processing. An inspection camera, for example, can convert YUYV to RGB565, detect a defect, draw its outline and encode the result as a JPEG. Depending on the chip, build configuration and image layout, Libs can accelerate individual operations with vector instructions, the Pixel Processing Accelerator (PPA) or the hardware JPEG engine.

Try the [C image processing example](examples/image_processing/README.md) or the [C++ ESPDet example](examples/model_inference/README.md). Both run directly on Libs without Python or a separate scheduler.

## Ways to use Libs

| Application | Integration |
| --- | --- |
| Native C/C++ application | Call Libs in your own task. Manage the frame pool and set memory budgets for the Libs context. |
| Asynchronous inference | Add [ESP-VISION Runtime](https://docs.espressif.com/projects/esp-vision/en/latest/esp32p4/native-framework/runtime/index.html) to queue jobs, select the latest frame or run a multi-stage plan on a worker task. |
| Interactive prototyping | Try the algorithms in [ESP-VISION](https://github.com/espressif/esp-vision). Its MicroPython firmware is one application built on Libs. It connects Python bindings to a camera, display and host tools so you can test a pipeline on the board. |

## What you can build

- **Image pipelines** can crop and resize frames, convert pixel formats, filter noise, draw overlays and encode JPEG.
- **Classical vision** can find blobs and lines, read QR codes and barcodes, and locate AprilTags without loading a neural network.
- **Model-based vision** supports ESP-DL and TensorFlow Lite Micro inference. Available tasks include classification, object detection, pose estimation, OCR and NanoTrack tracking. Select the backend for your model in the configuration table below.

## Requirements

The component targets ESP32-P4, ESP32-S3 and ESP32-S31. Use ESP-IDF 5.5 or later for P4/S3; S31 requires an ESP-IDF release that supports that chip (the pinned ESP-DL dependency requires at least 6.0). Hardware tests cover selected operations on P4X-EYE, S3-EYE and ESP32-S31. Validate the target, ESP-IDF version and image layouts used by your application.

Image processing is enabled by default. Enable optional backends in menuconfig:

| Option | Capability |
| --- | --- |
| `ESP_VISION_LIBS_IMAGE` | Pixels, transforms, filters, drawing and statistics |
| `ESP_VISION_LIBS_DRAW_FILL_PIE`, `ESP_VISION_LIBS_DRAW_COMPOSITE_PIE` | On dual-core S31, PIE rectangle fills and grayscale alpha blending are enabled by default for tasks pinned to CPU1. Other tasks and incompatible layouts use C. |
| `ESP_VISION_LIBS_FEATURES` | Traditional features including blobs, lines, QR codes and AprilTags |
| `ESP_VISION_LIBS_CODEC` | In-memory image probing, decoding and encoding |
| `ESP_VISION_LIBS_P4_JPEG_ENCODER` | Built by default on P4 and S31 with `ESP_VISION_LIBS_CODEC` and PSRAM enabled and flash encryption disabled. Pass a handle to `esp_vision_libs_jpeg_encoder_encode_into()`. A null handle selects software encoding. |
| `ESP_VISION_LIBS_HW_JPEG_DECODER` | On P4 and S31 with PSRAM enabled and flash encryption disabled, the codec prefers hardware for compatible baseline JPEGs. Software handles other inputs and hardware failures. Disable for software pixel values. S3 always uses software. |
| `ESP_VISION_LIBS_LEGACY_YUV422_CHROMA` | Restore the previous reversed chroma interpretation. The default uses Y0 Cb Y1 Cr for YUYV and Y0 Cr Y1 Cb for YVYU. |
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

Package changes are listed in [CHANGELOG.md](CHANGELOG.md). Original code uses [Apache-2.0](LICENSE); bundled third-party code retains the licenses and notices listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Component documentation

See the [component guide](https://docs.espressif.com/projects/esp-vision/en/latest/esp32p4/native-framework/libs/index.html) and [API reference](https://docs.espressif.com/projects/esp-vision/en/latest/esp32p4/native-framework/libs/reference.html) in the ESP-VISION Programming Guide.

## Benchmarks

Each test compares standalone Libs with a C reference on the same board using identical synthetic inputs. Times are median latency per call (P50) in milliseconds. Speedup is the C reference time divided by the optimized time. Ranges cover two P4X-EYE boards, with ratios computed separately on each board.

```mermaid
---
config:
  xyChart:
    width: 840
    height: 400
  themeVariables:
    xyChart:
      plotColorPalette: "#90cdeb, #0876b5, #d84b17"
---
xychart-beta horizontal
    title "Per-operation speedup over the C reference"
    x-axis ["P4 JPEG 480×480", "P4 JPEG 240×320", "S3 threshold packing", "P4 indexed blending", "P4 YUYV to RGB565", "S31 YUYV to RGB565", "P4 RGB565 crop"]
    y-axis "Speedup (×)" 0 --> 24
    bar [22.14, 16.38, 4.39, 3.60, 2.68, 2.07, 1.36]
    bar [19.59, 12.79, 4.39, 3.57, 2.68, 2.07, 1.36]
    line [1, 1, 1, 1, 1, 1, 1]
```

The orange line marks the C reference (1×). Dark blue shows the measured speedup. Light blue extends each bar from the lower to the higher result when two boards differ.

| Board | Operation and image size | C reference (ms) | Optimized (ms) | Speedup | Implementation |
| --- | --- | ---: | ---: | ---: | --- |
| P4X-EYE | RGB565 to JPEG, 240×320 | 23.247–23.499 | 1.419–1.837 | 12.79–16.38× | JPEG engine |
| P4X-EYE | RGB565 to JPEG, 480×480 | 69.048–69.469 | 3.118–3.546 | 19.59–22.14× | JPEG engine |
| P4X-EYE | 320×320 GRAY8 overlay on a 480×480 RGB565 canvas | 51.753–51.825 | 14.366–14.511 | 3.57–3.60× | Direct C palette and alpha blending |
| P4X-EYE | RGB565 center crop, 640×640 to 480×480 | 5.278–5.394 | 3.886–3.960 | 1.36× | Pixel Processing Accelerator (PPA) |
| P4X-EYE | YUYV to RGB565, 320×240 | 7.920 | 2.958 | 2.68× | PIE vector instructions |
| S3-EYE | GRAY8 threshold to a separate 1-bit bitmap, 319×48, 319-byte input stride | 1.070 | 0.244 | 4.39× | Xtensa CP3 vector instructions |
| S31-MOSAICO | YUYV to RGB565, 320×240 | 9.857 | 4.752 | 2.07× | PIE vector instructions |

**How to interpret the results**

- **JPEG** used identical RGB565 input, quality 40 and 4:2:0 sampling. The C encoder wrote into a fixed buffer. The hardware path reused a 128 KiB encoder buffer and included cache synchronization, validation and the output copy. Both streams decoded successfully. At 480×480, mean PSNR was 29.30 dB for software and 28.52 dB for hardware.
- **Drawing and cropping** matched the reference pixel for pixel. Both blend paths used 256-entry color and alpha palettes. Switching from staged imlib drawing to direct C blending reduced the reported temporary workspace for this draw from 565,032 bytes to zero. The PPA result covers cropping at 1× only. Non-unit scaling retains software sampling.
- **Vector operations** used the scalar C path as the baseline. The YUYV tests used standard chroma order and packed rows. The S3 test used a single threshold range and separate output. Expect different results for small regions, different strides or misaligned buffers.
- **Test conditions** were 400 MHz on P4, 240 MHz on S3 and 320 MHz on S31. Each path ran 30 timed calls, or 100 for S3. JPEG, drawing and cropping used ESP-IDF 6.2-dev, P4 conversion and S3 used 5.5.6, and S31 used 6.1.1. These measurements exclude camera capture, model inference, display and USB transfer. They cannot predict application frame rate.

On P4/S31 builds with the codec backend and PSRAM enabled and flash encryption disabled, the reusable JPEG encoder is built by default. Create an encoder with `esp_vision_libs_jpeg_encoder_create()` and reuse it with `esp_vision_libs_jpeg_encoder_encode_into()`. The original `esp_vision_libs_jpeg_encode_into()` stays allocation-free and software-only. Enable `ESP_VISION_LIBS_PPA_SRM` for eligible crops, `ESP_VISION_LIBS_CONVERSION_PIE` for P4/S31 conversions or `ESP_VISION_LIBS_S3_PIXEL_PIE` for S3 thresholding. The image example includes [P4](examples/image_processing/sdkconfig.p4-vector), [S3](examples/image_processing/sdkconfig.s3-vector) and [S31](examples/image_processing/sdkconfig.s31-vector) vector profiles. A hardware JPEG handle needs complete blocks in 16-byte-aligned, DMA-capable PSRAM. Ineligible inputs and failed hardware encodes fall back to software. The caller's JPEG output buffer needs no DMA alignment.
