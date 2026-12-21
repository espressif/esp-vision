# EQUES-EQ5M

The EQUES-EQ5M is the camera module for the ESP-Vision AI Camera at CES 2027. It pairs an ESP32-P4X with an SC2337P MIPI-CSI image sensor.

## Camera

The sensor runs at 1920 × 1080 RAW10 at 30 fps with the module's `sc2337p.json` tuning file. The firmware crops the central 1280 × 960 region and scales it to QQVGA (160 × 120), QVGA (320 × 240) or VGA (640 × 480). MicroPython scripts can request RGB565 or 8-bit grayscale. The default `main.py` uses QVGA RGB565 for host preview and USB UVC streaming.

## Hardware and flashing

The firmware requires PSRAM and at least 16 MiB of SPI flash. The 16 MiB layout reserves 7 MiB for the application and uses the remaining space after the application for a FAT volume. The module has no display, SD card slot or Wi-Fi.

Select **ESP32-P4 → EQUES-EQ5M** in the [ESP-VISION web flasher](https://vision.espressif.com/#flash). For local builds, use board ID `EQUES_EQ5M` and ESP-IDF target `esp32p4`. The high-speed USB-OTG CDC port supports EV-MUX and automatic entry into ROM download mode.

The current standard prebuilt firmware supports ESP32-P4 silicon revisions v3.1–v3.99. ESP32-P4 v1.3 requires a separately compiled and validated pre-v3 bootloader and application; the v3.x image must not be forced onto it.
