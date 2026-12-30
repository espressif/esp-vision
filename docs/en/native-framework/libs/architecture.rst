Native Libs boundaries and document status
======================================================================

:link_to_translation:`zh_CN:[中文]`

Supported responsibility boundary
----------------------------------------------------------------------

``esp_vision_libs`` is the synchronous C ABI for image processing, model inference and vision tasks. Input/output storage belongs to the caller; contexts manage library-owned workspaces and model resources. Frame pools, leases, background workers, task affinity, camera/LCD/DMA coordination and language-object lifetime belong to the consumer or platform. Runtime is an optional consumer and is not required for direct C/C++ use.

Project ISP controls, including gamma/AWB, remain in platform and must not introduce hardware dependencies into Libs. Python camera controls use the optional ``sensor.get_isp()/set_isp()`` and IPA interfaces, adapted by ``modules/py_sensor_isp.c`` to ``platform/camera_isp.h`` and board backends; supported controls depend on the camera/ISP. The image ISP names remain explicitly unavailable; retired software ISP bindings are not a fallback for camera controls.

Source and implementation status
----------------------------------------------------------------------

The headers for shared types and context live directly under ``include/``. Their common implementation lives directly under ``src/`` and provides the foundation for image, model and task operations. Each operation family owns its input validation and uses the common resource rules. Private backends own engine-specific types and adaptation. Python image/model/task bindings and platform software codecs/LCD rendering call the public ABI. Python keeps object conversion, VFS, GC-visible buffers and native-owner finalization; platform keeps hardware JPEG, camera/LCD/DMA and its output caches. The former independent imlib/ZXing IDF targets and platform NanoTrack implementation have been removed. OpenMV Python object storage and value compatibility, including the GC allocation owner, live in ``modules/image_compat/``. The binding projects that storage into a borrowed Libs image view or an encoded byte span at the call boundary. Camera observation and LCD capture already produce Libs views, which the platform feeds directly into JPEG encoding. The platform keeps the independent camera observation copy and hardware DMA staging required by their respective owners. The Libs backend uses a private OpenMV image type internally. The repository boundary check restricts Python image compatibility headers to the binding.

The AtomS3R-M12 camera backend takes a JPEG frame from the board driver and returns the driver-owned frame after decode. The JPEG service receives the driver's bytes and the destination Libs image buffer directly. The firmware compatibility type is used at the Python snapshot boundary. The board retains sensor configuration and capture buffer ownership, while Libs owns the synchronous codec implementation and its workspace.

Consumers can include ``esp_vision_libs.h`` or select individual operation headers. The shared point, rectangle, pixel format and image descriptors in ``esp_vision_libs_types.h`` travel between operations. The private imlib adapter maps these descriptors to native engine types for the duration of a synchronous call.

Filled rectangles and masked clear write directly to caller-owned GRAY1, GRAY8 and RGB565_LE canvases, including padded or unaligned rows, with zero workspace and no changes to padding. Rectangle outlines also write directly to tightly packed, even-width RGB565_LE canvases with a four-byte aligned base. Other outline layouts use staging and preserve row padding. Histogram inputs, difference images and filter masks may also be borrowed for the synchronous call when their layout is compatible. Neighborhood filters retain workspace for the pixels they modify.

The component package includes a C image example and a C++ model inference example under ``examples/``. The model example embeds an application-supplied ESPDet asset and filters caller-owned pixels, borrows the result for inference and draws detections in source coordinates using public APIs; it requires neither Python nor Runtime.

Model metadata remains valid across synchronous inference until unload. Libs owns stable tensor dimensions, including when a backend temporarily reshapes its internal tensors during execution.

Standalone ESP32-S3 Libs uses the C word loop for inversion by default. S3-EYE and S3 DevKitC UVC firmware enable CP3 inversion. ``CONFIG_ESP_VISION_LIBS_S3_INVERT_PIE`` enables CP3 for pinned tasks when the input and output spans have the same offset modulo 16 and at least 64 bytes remain after alignment. C handles the prefix and tail. Binary AND, OR, XOR and their complements use the independent ``CONFIG_ESP_VISION_LIBS_S3_BITWISE_PIE`` option. Packed color conversion continues in C when row alignment prevents CP3 from running across the full image.

S3 DevKitC UVC firmware uses a 32 KiB instruction cache to reduce misses when moving between Python bindings and scalar fallbacks. This leaves 16 KiB less internal RAM than the 16 KiB cache configuration. When PSRAM starts successfully, the initial Python heap grows from 64 KiB to 112 KiB to reduce garbage collection during repeated image copies. If a contiguous allocation for an aligned frame of at least 8 KiB and less than 32 KiB fails early in a collection cycle, the allocator can request a 64 KiB split plus 2 KiB of metadata before collecting. It only tries this when the largest available split is at least twice that size. If the request fails, normal collection and retry still apply. On this board the collector processes four consecutive continuation blocks of a single allocation together. It checks each block individually when a group includes an allocation head. Use ``copy=True`` for independent results. When each frame can overwrite the previous result, reuse a destination image with ``out=`` to avoid allocating a pixel buffer per frame.

ESP-DL on ESP32-P4
----------------------------------------------------------------------

With the pinned ESP-DL 3.3.13 backend, Libs normalizes PIE alignment before the first ESP-DL configuration setter in a model execution scope, and restores the caller's alignment and rounding fields on exit and before cooperative yields. The scope reads PIE state only when ESP-DL itself first calls a wrapped setter; CPU-only graphs that never call one do not acquire PIE through this scope. AUTO worker dispatches use their own scopes on the ESP-DL worker tasks; this also applies to other users of that shared worker implementation. These measures address the observed initial-state dependence of the tested convolution, not a general numerical-equivalence guarantee for all models or operators.

On IDF ports without per-task PIE configuration preservation, an unrelated task that changes PIE state while an operation is executing can still affect that operation. Applications sharing PIE across tasks must coordinate their use according to the platform and ESP-DL constraints. This behavior does not change the caller's responsibility for task affinity.

Current documentation and precedence
----------------------------------------------------------------------

See :doc:`usage` for the C API ownership contract and :doc:`reference` for declarations generated from the public headers.

Threshold lists for binary, histogram/statistics and regression are not limited to 32 items; array sizes, backend sample-count bounds and context budgets still apply. Blobs retain a 32-item limit because each threshold occupies one bit of the public ``uint32_t threshold_code``. Order, duplicate contributions, empty predicates and per-item inversion are preserved.

Superseded material
----------------------------------------------------------------------

Older descriptions that give every operation family a flat header, place frame pools/LCD workers/executors in Libs, or require a Runtime for direct C/C++ calls are superseded. Historical S0 frame/executor attachments and the earlier media architecture are not implementation requirements. Numerical image contracts may still be used as numerical references; they do not restore obsolete scheduling or ownership scope.
