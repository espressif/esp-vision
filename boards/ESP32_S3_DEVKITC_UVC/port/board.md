The following firmware is applicable to the ESP32-S3-DevKitC-1 development
board based on ESP32-S3, using the N16R8 module.

This board must be equipped with 16 MiB external SPI Flash and 8 MiB Octal
SPI PSRAM. The default configuration enables the ESP32-S3 target, UART REPL
on the onboard USB-UART bridge, the ESP-VISION 16 MiB flash layout, USB Host
UVC camera support, and ST7789 SPI LCD support. Native USB Device,
USB-Serial-JTAG and SD card support are disabled because GPIO19/20 are
wired to the camera.

The classroom kit is validated with a 720p USB UVC+UAC composite camera
(USB 1.1 Full-Speed with onboard MJPEG; Taobao item 848914354287, the USB
Stream accessory used with ESP32-S3-BOX-3). Advertised modes include
1280x720@15 FPS, 640x480@30 FPS and 320x240@30 FPS. This firmware uses the
UVC function only. Other UVC gadgets are not claimed compatible: the
ESP32-S3 USB PHY is Full-Speed and requires a MJPEG Full-Speed camera.

Connect the host PC to the DevKit UART Type-C port. Camera wiring is
D- = GPIO19 and D+ = GPIO20. The LCD is a 2.0" ST7789 320x240 panel
(GMT020-02-8P) on CLK=GPIO4, MOSI=GPIO5, RST=GPIO6, DC=GPIO7, CS=GPIO15
and BL=GPIO16 (active high).
