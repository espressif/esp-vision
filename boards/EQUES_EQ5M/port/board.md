The following firmware is applicable to the EQUES EQ5M board based on ESP32-P4.

The current standard prebuilt firmware supports ESP32-P4 silicon revisions v3.1–v3.99. ESP32-P4 v1.3 requires a separately compiled and validated pre-v3 bootloader and application; the v3.x image must not be forced onto it.

The board must be equipped with at least 16 MiB external SPI Flash and PSRAM. The application partition is 7 MiB and the FAT volume uses the rest. The default configuration enables the SC2337P MIPI-CSI camera at 1920x1080 RAW10 30 fps with the board's own IPA tuning file, `sc2337p.json`. EV-MUX and automatic ROM download use the high-speed USB-OTG CDC port. The board has no display, SD card or Wi-Fi. Camera output is QQVGA, QVGA or VGA, scaled from the central 1280x960 window.
