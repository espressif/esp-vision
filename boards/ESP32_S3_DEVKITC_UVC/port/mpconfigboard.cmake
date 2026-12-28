set(IDF_TARGET esp32s3)

set(SDKCONFIG_DEFAULTS
    boards/sdkconfig.base
    boards/ESP32_S3_DEVKITC_UVC/sdkconfig.devkitc_uvc
    boards/ESP32_S3_DEVKITC_UVC/sdkconfig.board
)

# Keep the bring-up independent of optional MicroPython submodules.
set(MICROPY_PY_BTREE OFF)
