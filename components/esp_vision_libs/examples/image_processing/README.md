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
