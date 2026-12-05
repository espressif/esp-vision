# ESP-DL schema declarations

`espdl_generated.h` is generated from `fbs_loader/espdl.fbs` shipped by the MIT-licensed `espressif/esp-dl` component, version 3.3.13. The schema has SHA-256 `ac6aa1f327c927291df9c72701df8e96410170611fbc3cfdf8187a33516630ec`. The component publisher declares MIT in its manifest; its copyright and license are retained in `LICENSE`. No algorithm implementation is copied.

Regenerate with FlatBuffers `flatc` 25.9.23 using `flatc --cpp --scoped-enums -o <output> <esp-dl-component>/fbs_loader/espdl.fbs`.

The local `flatbuffers/` directory contains the 16 headers transitively included by `flatbuffers/flatbuffers.h` at version 25.9.23. They are copied from `espressif/esp-tflite-micro` 1.3.7, with one trailing-whitespace cleanup. That distribution's build and allocator adaptations give both backends matching definitions in the same build. The headers retain their Apache-2.0 license in `LICENSE.flatbuffers`. The ESP-DL verifier uses these headers directly and has no package dependency on TFLite Micro.
