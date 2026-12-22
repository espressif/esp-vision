Get Started
===========

:link_to_translation:`zh_CN:[中文]`

To start with an AI assistant, :ref:`install ESP-VISION for Codex <esp-vision-codex-install>` or follow the :doc:`setup guide for other clients <../how-to/esp-vision-plugin>`. The steps below cover building firmware from source.

Prerequisites
-------------

- ESP-IDF **v5.5.6** for ESP32-P4/S3 boards, or **release/v6.1** for ESP32-S31 boards. Source the matching checkout's ``export.sh`` so that ``idf.py`` is on ``PATH``.
- A board listed in :doc:`../target-support/index` for the selected chip.

.. warning::

   CI and released firmware qualify only these board/IDF combinations. v5.5.6 is a pinned patch release; S31 follows the maintained ``release/v6.1`` branch. Other IDF versions may change ESP-IDF or managed-component APIs, fail to build, or change runtime behavior and the available MicroPython APIs. Adapting source, overlays or dependencies and repeating hardware verification may be necessary. The project README describes the optional MicroPython feature differences.

.. note::

   When building on Windows, install `Visual Studio Build Tools <https://visualstudio.microsoft.com/visual-cpp-build-tools/>`_ before running ``idf.py``. In the Visual Studio Build Tools installer, select the "Desktop development with C++" workload and make sure the "MSVC v143 - VS 2022 C++ x64/x86 build tools" component is selected.

Build, Flash, and Monitor
-------------------------

Clone the repository with submodules, then use the board-aware ``idf.py`` extension from the repository root:

.. code-block:: bash

   git clone --recursive https://github.com/espressif/esp-vision.git esp-vision
   cd esp-vision

Replace ``/dev/ttyACM0`` in the command below with the actual port. For the native USB-OTG connector, first see :ref:`idf-usb-otg-flash`.

.. only:: esp32p4

   .. code-block:: bash

      idf.py --board ESP32_P4X_EYE -p /dev/ttyACM0 build flash monitor

.. only:: esp32s3

   .. code-block:: bash

      idf.py --board ESP32_S3_EYE -p /dev/ttyACM0 build flash monitor

.. only:: esp32s31

   .. code-block:: bash

      idf.py --board ESP32_S31_KORVO -p /dev/ttyACM0 build flash monitor

The command first runs ``prepare-micropython``: it verifies that ``lib/micropython`` is checked out at the pinned MicroPython v1.28.0 commit, exports a clean MicroPython build copy under ``build/micropython/``, applies ``overlay/micropython/`` to that copy, then projects each ``boards/<BOARD>/port/`` onto the copy's ``ports/esp32/boards/<BOARD>/``. ``lib/micropython`` is never dirtied.

Common idf.py Commands
----------------------

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Command
     - Description
   * - ``idf.py --board <BOARD> build``
     - Build firmware for a board.
   * - ``idf.py --board <BOARD> app``
     - Build the application for a board.
   * - ``idf.py --board <BOARD> -p <PORT> app-flash``
     - Build as needed and flash only the application at its configured partition offset.
   * - ``idf.py --board <BOARD> -p <PORT> flash``
     - Build and flash firmware.
   * - ``idf.py --board <BOARD> -p <PORT> monitor``
     - Open the serial monitor.
   * - ``idf.py --board <BOARD> menuconfig``
     - Open menuconfig.
   * - ``idf.py --board <BOARD> -p <PORT> erase-flash``
     - Erase flash.
   * - ``idf.py --board <BOARD> clean``
     - Clean board build output.
   * - ``idf.py --board <BOARD> fullclean``
     - Remove the complete build directory for the selected board.

.. _idf-usb-otg-flash:

Automatic ROM entry over USB-OTG
----------------------------------

If the board runs ESP-VISION firmware with CDC automatic download support, pass the **runtime USB-OTG serial port** to ``flash`` or ``app-flash``. The repository's ``idf.py`` extension uses pySerial and esptool from ESP-IDF. You can leave BOOT released and skip installing Node.js or ``esp-vision-device``.

Supported boards are ``ESP32_P4X_EYE``, ``ESP32_S3_EYE``, ``AtomS3R-M12``, ``ESP32_S31_KORVO`` and ``ESP32_S31_MOSAICO``. For a Mosaico with the Iris layout, follow :ref:`iris-app-flash` instead.

Choose a port and what to flash
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

#. Connect the board's USB-OTG device connector. Close serial clients such as the IDE and monitor, eject any mounted USB disks exposed by the board and leave the cable connected.
#. Run ``python -m serial.tools.list_ports -v`` in the activated ESP-IDF environment. Identify the board by its product name, such as ``ESP-VISION ESP32-P4X-EYE``, and serial number. The same board may expose a separate ``USB JTAG/serial debug unit`` interface. Use ``-p`` to select a port when multiple boards of the same model are connected.
#. Run one of the following commands from the repository root. These examples use a P4X EYE with the ordinary partition layout. Replace ``/dev/ttyACM0`` with the current runtime port.

**Full flashing** writes the bootloader, partition table and application from the current build manifest.

.. code-block:: bash

   idf.py --board ESP32_P4X_EYE -p /dev/ttyACM0 flash

**Application-only flashing** requires a matching partition layout and boot selection.

.. code-block:: bash

   idf.py --board ESP32_P4X_EYE -p /dev/ttyACM0 app-flash

Both commands build as needed. Before writing, the extension requests ROM entry using CDC DTR/RTS, finds the re-enumerated port and verifies the chip and factory MAC. After the default hard reset it waits for the same board to return. Append ``monitor`` to either command to open the new runtime port. Running ``monitor``, ``build`` or ``erase-flash`` alone does not trigger this automatic download sequence.

Progress and troubleshooting
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. list-table::
   :header-rows: 1
   :widths: 36 64

   * - Symptom
     - What to do
   * - ``Waiting for ROM download``
     - If the original port disappears, the wait limit increases from 10 to 120 seconds. Keep the board connected to the same USB socket while it re-enumerates. On Linux, the extension also waits for read and write permissions on the serial port.
   * - ``Timed out waiting for ROM download``
     - List the ports again. If the board has entered ROM, retry with its current download port in ``-p``. If older firmware is still running, enter ROM manually as described below.
   * - ``Reset disabled in sdkconfig``
     - The build disables reset before flashing. Enter ROM manually and select the download port, or enable reset before flashing in ``menuconfig``.
   * - Board, chip or MAC mismatch
     - The extension stopped before writing. Check ``--board``, ``-p`` and the serial number. Keep the same board connected throughout the build.
   * - Timeout waiting for runtime after successful write verification
     - Check the boot log and current port. Confirm that the intended application started and exposes USB CDC. Press RESET if necessary, then check the firmware version.

For blank devices, older firmware without automatic download support or hosts that cannot identify the USB descriptors, hold BOOT, press and release RESET, then release BOOT. List the ports again and select the ROM download port. Use ``flash`` for a first installation of ordinary firmware on a blank device. Explicit ROM, USB-Serial-JTAG and UART ports use the native IDF flashing procedure. For identification and reset details, see :ref:`usb-rom-handoff`.

.. _idf-app-flash:

Application-only Flashing
-------------------------

``app`` and ``app-flash`` are supported for every supported board/ESP-IDF combination, including ordinary firmware with Iris disabled. ``app-flash`` uses the current build's partition table to select the application address; it does not write the bootloader, partition table, OTA metadata or data partitions. The board must already have the matching layout and boot selection. It does not provision a blank device or migrate partitions.

This example assumes a P4X EYE with matching ordinary firmware. Set ``PORT`` to the runtime USB-OTG CDC port or ROM download port and ``ESP_VISION_WORK_DIR`` to a writable directory outside the checkout. Keep a separate build directory for each firmware configuration.

.. code-block:: console

   idf.py --board ESP32_P4X_EYE -B "$ESP_VISION_WORK_DIR/build/ESP32_P4X_EYE" \
     -p "$PORT" app-flash

Ordinary ``flash`` still writes the full build's flashing manifest. Only when ``ESP_VISION_ENABLE_IRISFW=ON`` does root ``flash`` automatically select ``app-flash``; the retained Mosaico layout uses ``0x210000``, which must not be assumed for other configurations. See :ref:`iris-app-flash` for Iris-specific setup and verification.

Run Your First Script
---------------------

After flashing, connect over the REPL and try the camera. Each :doc:`../api-reference/index` module page links the runnable ``example/`` scripts for that API.
