# OpenMV I/O reference fixtures

These MIT files retain their original headers and bytes from ESP-VISION commit `0a23a03e`. They are frozen input sources for existing VFS lifetime and legacy PNG availability fixtures, not firmware build inputs. Production image algorithms live only in the private backends of `components/esp_vision_libs`; consumer VFS and storage support lives in `modules/py_image_*.c`.

- `imlib.c`: SHA-256 `2f21eeef19470084b81f6244ed3b24270d0f600deb938e5811964b06e6032f04`.
- `jpege.c`: SHA-256 `f9aae645a67b11ecec897d641b7885ad3bcd93a4d65723d9b946e2ccca83b75f`.
- `png.c`: SHA-256 `9f49eb704ce40f8a6f7be195e1b3a22e2c46373b040d1bbe12399e2b3f0bf80d`.

`binding_vfs.h` preserves the MIT cleanup and geometry-call fragment from `modules/py_image.c` at `84a45986` (SHA-256 `dad2286077b95baa46d7adfed7a3fdfa50db215ae270bfc1ec47d0632e8c6a4f`). It drives the unchanged production VFS implementation under stream faults; it does not validate the replacement Python image constructor.
