# ESP Vision Libs

`esp_vision_libs` provides synchronous image processing and traditional computer vision through a C ABI. Applications own input and output buffers. A context owns bounded internal RAM and PSRAM workspace and library resources. The public headers support C11 and C++17.

Start with the [public umbrella header](include/esp_vision_libs.h) for capability gates and the [context API](include/esp_vision_libs_context.h) for memory. Each operation header documents its input ownership, output capacity and return values.

[Image processing, codecs, and classical vision](docs/image-algorithms.md)

## Requirements

The component targets ESP32-P4, ESP32-S3 and ESP32-S31. Use ESP-IDF 5.5 or later for P4/S3; S31 requires an ESP-IDF release that supports that chip. Hardware validation currently covers P4X-EYE with ESP-IDF 5.5.4. Other target/version combinations require their own application validation.

Image processing is enabled by default. Enable optional backends in menuconfig:

| Option | Capability |
| --- | --- |
| `ESP_VISION_LIBS_IMAGE` | Pixels, transforms, filters, drawing and statistics |
| `ESP_VISION_LIBS_FEATURES` | Traditional features including blobs, lines, QR codes and AprilTags |
| `ESP_VISION_LIBS_CODEC` | In-memory image probing, decoding and encoding |
| `ESP_VISION_LIBS_BARCODE` | Code128 and EAN/UPC reading |
| `ESP_VISION_LIBS_PNG_DECODE` | PNG decode, with CODEC enabled; off by default |

Use `esp_vision_libs_get_capabilities()` to query the compiled operations.

PNG decode additionally resolves `espressif/libpng` 1.6.59~1 and `espressif/zlib` 1.4.0. The caller supplies the RGB background used for transparency. The decoder returns the PNG default image, including for APNG, and does not encode PNG. See [third-party notices](THIRD_PARTY_NOTICES.md) for distribution requirements.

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

## API and ownership

Image calls finish in the caller's task. Explicit context budgets cover library-owned buffers. Some ZXing allocations leave `accounting_complete` false.

Package changes are listed in [CHANGELOG.md](CHANGELOG.md). Original code uses [Apache-2.0](LICENSE); bundled third-party code retains the licenses and notices listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). [中文说明](README.zh_CN.md).
