Solution Architecture
=====================

:link_to_translation:`zh_CN:[中文]`

ESP-VISION separates host tools, online knowledge and device firmware. IDE and custom SDK applications use Device Core directly. AI clients and independent agents use the plugin Skill, its bundled Device CLI for local device operations, and the official online Knowledge MCP over HTTPS. Device CLI calls Device Core; the SDK implements the host side of EV-MUX v4 over board-supported USB CDC, USB Serial/JTAG, UART or TCP. Device firmware combines MicroPython, vision/inference modules, platform services and board backends. Firmware code is further layered by whether it touches MicroPython (``mp_obj_t`` / ``py/*.h``).

.. figure:: ../../_static/esp-vision-architecture-adaptive.svg
   :align: center
   :alt: ESP-VISION layered architecture

   Local device control through Device CLI / Device Core, with a separate online Knowledge MCP service

Layered Overview
----------------

- **Host applications**: IDE presents editing/debugging UI; custom applications use the SDK; AI clients and independent agents select tools for the task. Agents own their AI loop.
- **Plugin** (``host/esp-vision-plugin``, ``@esp-vision/plugin``): packages one capability-oriented Skill, a fixed Device CLI and the official Knowledge HTTP endpoint configuration for Codex, Claude Code and WorkBuddy, with separate WorkBuddy Expert, QoderWork and Cursor export adapters. Host loading and marketplace approval require platform acceptance.
- **Device CLI** (``host/device-cli``, ``@esp-vision/device-cli``): exposes device operations through shell commands, JSON results, streamed events and binary output files. Both the plugin copy and the standalone command use public Device Core APIs.
- **Knowledge MCP** (``host/knowledge-mcp``, ``@esp-vision/knowledge-mcp``): provides API, documentation and example queries from a versioned snapshot. The official plugin connects to the online HTTP service; the npm package supports stdio and HTTP for self-hosting. Main builds the snapshot, npm archive and immutable image; website deploys that image. HTTP records anonymous daily aggregates.
- **Device Core** (``host/device-core``): the independently versioned ``@esp-vision/device-core`` npm package owns protocol parsing, request correlation, sessions, keepalive and operation lifecycles. The diagram selects representative API names instead of listing every method; complete contracts are in :doc:`../device-core/api`.
- **EV-MUX v4**: the runtime wire protocol between Core and firmware, covering framing, logical channels, ownership and VM epochs across USB CDC, USJ, UART and TCP. Host adapters and network bridges carry bytes without creating another session owner.
- **Device application**: MicroPython scripts run on the board and call its Python bindings. They can continue running after a host disconnects.
- **Bindings** (``modules/``): the ``USER_C_MODULES`` layer. The main modules ``image``, ``sensor``, ``display``, ``espdl``, and ``tflite`` self-register via ``MP_REGISTER_MODULE``. ``py_imageio.c`` provides the ``image.ImageIO`` type, and ``py_helper.c`` is shared helper code. Bindings only do object conversion and light API adaptation; synchronous vision/inference algorithms live in Libs, and hardware coordination lives in ``platform/``.
- **Platform services** (``platform/``): self-written ESP32 glue. ``ev_channel.c`` / ``ev_mux.c`` / ``ev_control_transport.c`` / ``ev_stdio.c`` (EV-MUX / EV-ATP transport), ``preview.c`` (EV-MUX JPEG preview), ``display.c`` (generic display layer), ``sdcard.c`` (mount at ``/sdcard``), ``usb_msc.c`` (exposes the ``ffat`` partition over TinyUSB MSC), ``usb_auto_download.c`` (S3/P4 OTG CDC reset/download protocol), ``jpeg.c`` (hardware or software JPEG), ``debug.c``, and ``main.c`` (startup init plus the soft-reset loop).
- **Native Libs** (``components/esp_vision_libs/``): shared synchronous image processing, inference and task C ABI. OpenMV/ESP-DL/TFLite/ZXing engines are private backends. Python retains OpenMV-compatible storage, GC owners and VFS handling in the binding. It passes borrowed Libs views or encoded byte spans to platform consumers. Camera observation and LCD capture also publish Libs views. :doc:`/native-framework/index`.
- **Board backends** (``boards/<BOARD>/``): per-board configuration and the real camera/display/sdcard implementations. P4X and S31 use ``esp_video``/V4L2; P4X also uses PPA, while S3 uses ``esp32-camera``.
- **MicroPython + overlay**: MicroPython v1.28.0 is the fixed baseline; project changes live in ``overlay/micropython/`` and are applied to a generated build copy under ``build/micropython/``.

Host-provided byte transports implement physical I/O beneath the SDK protocol. LAN DNS-SD discovery is an enumeration path before connection; ROM firmware flashing uses a separate loader lifecycle and does not send application images through EV-MUX. Firmware and SDK versions remain independent. See :doc:`../device-core/index` for host integration and API documentation.

Capture-to-Output Data Flow
---------------------------

.. blockdiag::

   blockdiag {
     orientation = portrait;

     sensor [label = "Camera sensor"];
     snap   [label = "sensor.snapshot()"];
     img    [label = "image.Image\n(reusable framebuffer)"];
     proc   [label = "Libs processing /\nAI inference"];
     lcd    [label = "display.write()\n-> LCD"];
     prev   [label = "img.flush()\n-> EV-MUX preview"];

     sensor -> snap -> img;
     img -> proc;
     img -> lcd;
     img -> prev;
   }

``sensor.snapshot()`` captures a frame into a reusable framebuffer wrapped as an ``image.Image``. Scripts then invoke the shared synchronous Libs algorithms through Python bindings, and send it to the LCD with ``display.write()`` or to the host preview with ``img.flush()``.

Communication Subsystem
-----------------------

EV-MUX v4 owns user/debug streams together and multiplexes channels onto the current USJ, USB, UART or TCP owner link. MicroPython HAL, C stdio, IDF logs and JPEG preview have distinct producer paths.

Detailed architecture, interfaces, acquisition, framing, Python/files/images and acceptance are in :doc:`../communication/index`. The current Python traceback/sys.stderr path is documented in :doc:`../communication/architecture`. This keeps one canonical communication chapter rather than duplicating it in architecture and Agent guides.

Source Tree
-----------

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - Path
     - Responsibility
   * - ``host/device-core/``
     - Public host SDK and transport adapters (``@esp-vision/device-core``).
   * - ``host/device-cli/``
     - Standalone device command toolkit (``@esp-vision/device-cli``).
   * - ``host/knowledge-mcp/``
     - Knowledge MCP runtime, packaged snapshot and server image (``@esp-vision/knowledge-mcp``).
   * - ``host/esp-vision-plugin/``
     - Skill, bundled CLI, Knowledge endpoint configuration and installer (``@esp-vision/plugin``).
   * - ``idf_ext.py``
     - Board-aware ``idf.py`` extension for the repository root.
   * - ``micropython.cmake``
     - Integration hub: registers user modules, platform and board sources, include paths, the public Libs component, and ``ulab``.
   * - ``lib/``
     - Pinned third-party submodules (MicroPython and ``ulab``).
   * - ``overlay/micropython/``
     - ESP-VISION MicroPython delta, using the MicroPython path layout.
   * - ``boards/``
     - Per-board config, frozen manifests, and board peripheral backends.
   * - ``platform/``
     - Shared runtime services (camera, preview, storage, display, USB, JPEG).
   * - ``modules/``
     - MicroPython C/C++ bindings (``sensor``, ``image``, ``display``, ``imageio``, ``espdl``, ``tflite``, plus chip-dependent ``h264`` and ``rtsp``).
   * - ``components/``
     - ESP-IDF components, including native Libs with its private engines and ZXing-C++ submodule.
   * - ``models/``
     - Optional model assets loaded from board storage at runtime.
   * - ``example/``
     - MicroPython example scripts.
   * - ``stubs/``
     - ``.pyi`` type stubs describing the C modules.

Board Composition
-----------------

A board is defined in a single tree, ``boards/<BOARD>/``:

- ESP-VISION side (top level): ``boardconfig.h``, ``manifest.py``, and optional ``camera.c`` / ``display.c`` / ``sdcard.c``.
- MicroPython port side (``boards/<BOARD>/port/``): ``IDF_TARGET`` value, sdkconfig, partitions, and USB strings. The build projects this subdirectory onto ``ports/esp32/boards/<BOARD>/`` of the generated MicroPython copy.

See :doc:`../how-to/add-board` for the step-by-step procedure.

Chip-Dependent Sources
----------------------

``micropython.cmake`` selects modules from ``IDF_TARGET`` and the board profile. The ESP32-P4 build includes ``h264`` and ``rtsp``. P4X-EYE and P4X-Function-EV-Board also enable the ZXing-C++ barcode backend in their standard firmware. See :doc:`../target-support/index` for the resulting public API matrix.

MicroPython Overlay
-------------------

ESP-VISION uses MicroPython v1.28.0 as a fixed upstream baseline. Project changes to the ESP32 port live under ``overlay/micropython/``. The ``prepare-micropython`` build step applies that tree to a generated copy under ``build/micropython/idf<ESP_IDF_VERSION>/micropython/``; the ``lib/micropython`` submodule remains a clean upstream reference.

For how ESP-VISION relates to its upstream projects, see :doc:`../project-relationship/index`; for the license of each component, see :doc:`../license/index`.

The same Device Core firmware API supports two explicit ROM operations: default application-only update with layout matching, and complete installation for blank devices using bootloader/partition/application manifests. Neither operation uses EV-MUX for firmware payloads; IDE/Agent/CLI share its validation and readback logic rather than implementing separate flashing workflows.
