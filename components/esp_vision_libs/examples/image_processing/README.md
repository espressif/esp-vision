# C image processing example

This application creates an internal-memory context, inverts eight GRAY8 pixels through the public C API, verifies every output byte, and destroys the context. It needs no camera, model files or PSRAM. All application source and configuration are contained in this directory; the only component dependency is `espressif/esp_vision_libs`.

The application manifest resolves the published component. To build with a local checkout or an unpublished candidate, add an `override_path` to the `espressif/esp_vision_libs` entry in `main/idf_component.yml` and point it at the component directory.

From this example directory, with ESP-IDF exported, run:

```sh
: "${ESP_VISION_WORK_DIR:?Set an external build workspace}"
mkdir -p "$ESP_VISION_WORK_DIR/tmp"
export TMPDIR="$ESP_VISION_WORK_DIR/tmp" TMP="$ESP_VISION_WORK_DIR/tmp" TEMP="$ESP_VISION_WORK_DIR/tmp"
idf.py -B "$ESP_VISION_WORK_DIR/image-build" \
  -D SDKCONFIG="$ESP_VISION_WORK_DIR/image-sdkconfig" -D IDF_TARGET=esp32p4 app
```

Configure flash parameters for the actual board and flash using its documented partition layout. Expected console output is `ESP_VISION_LIBS_IMAGE_PROCESSING PASS operation=0 cleanup=0`. An unavailable image backend or incorrect output prints FAIL. This small example demonstrates ownership and API use, not a performance benchmark.

For larger P4 workloads, append `-D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.p4-vector"` when configuring a fresh build. Use a task pinned to a core, 16-byte-aligned rows and a separate aligned output for conversions. The optional profile enables experimental PIE kernels including half-scale GRAY8 AREA and exhaustive template dot products. The eight-pixel example itself remains a functional check. Select PPA and JPEG separately according to the application buffer and ownership requirements.

For ESP32-S3, use a fresh configuration with `-D IDF_TARGET=esp32s3 -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.s3-vector"`. The optional profile enables CP3 for eligible bitwise, pixel, median and morphology operations. Inversion uses CP3 when the buffer offsets match modulo 16 and at least 64 bytes remain after alignment. On dual-core builds pin the calling task to either core. Align row starts and strides to 16 bytes, including after cropping, and supply a separate aligned destination for color conversion. A tightly packed odd-width grayscale bitmap threshold can use CP3 on only a fraction of the rows. Measure the application workload before changing the layout.

On dual-core ESP32-S31, use ESP-IDF 6.1 and a fresh configuration with `-D IDF_TARGET=esp32s31 -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.s31-vector"`. Only CPU1 has PIE. This profile pins the main task to CPU1 and enables RGB565 arithmetic, conversion, median, morphology and bitmap thresholding. Libs also enables PIE solid rectangle fills and grayscale alpha compositing by default on dual-core S31. Pin any separate processing task to CPU1 as well. Use 16-byte-aligned rows and disjoint conversion buffers. The eight-pixel inversion checks the API only.
