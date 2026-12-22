快速入门
========

:link_to_translation:`en:[English]`

使用 AI 助手开发时，可以 :ref:`为 Codex 安装 ESP-VISION <esp-vision-codex-install>`，或查看 :doc:`其他客户端的接入指南 <../how-to/esp-vision-plugin>`。下文介绍如何从源码构建固件。

前置条件
--------

- ESP32-P4/S3 开发板使用 ESP-IDF **v5.5.6**，ESP32-S31 开发板使用 **release/v6.1**；请 source 对应 checkout 的 ``export.sh``，使 ``idf.py`` 位于 ``PATH`` 中。
- 一块列在 :doc:`../target-support/index` 中且与所选芯片对应的开发板。

.. warning::

   CI 和发布固件仅验证上述开发板与 IDF 组合。v5.5.6 固定到补丁版本；S31 跟随 ``release/v6.1`` 维护分支。其它 IDF 版本可能涉及 ESP-IDF 或托管组件 API 变更，导致编译失败、运行行为变化，或改变可用的 MicroPython API；可能需要适配源码、overlay 或依赖，并重新进行硬件验证。可选 MicroPython 功能差异见项目 README。

.. note::

   在 Windows 平台编译时，请先安装 `Visual Studio Build Tools <https://visualstudio.microsoft.com/visual-cpp-build-tools/>`_，再运行 ``idf.py``。在 Visual Studio Build Tools 安装器中，请勾选 “Desktop development with C++”（使用 C++ 的桌面开发）工作负载，并确认已勾选 “MSVC v143 - VS 2022 C++ x64/x86 build tools” 组件。

构建、烧录与监视
----------------

带子模块克隆仓库，然后在仓库根目录使用板级感知的 ``idf.py`` 扩展：

.. code-block:: bash

   git clone --recursive https://github.com/espressif/esp-vision.git esp-vision
   cd esp-vision

请将下方命令中的 ``/dev/ttyACM0`` 换成实际端口。使用原生 USB-OTG 口时，先参阅 :ref:`idf-usb-otg-flash`。

.. only:: esp32p4

   .. code-block:: bash

      idf.py --board ESP32_P4X_EYE -p /dev/ttyACM0 build flash monitor

.. only:: esp32s3

   .. code-block:: bash

      idf.py --board ESP32_S3_EYE -p /dev/ttyACM0 build flash monitor

.. only:: esp32s31

   .. code-block:: bash

      idf.py --board ESP32_S31_KORVO -p /dev/ttyACM0 build flash monitor

该命令会先运行 ``prepare-micropython``：校验 ``lib/micropython`` 已检出到固定的 MicroPython v1.28.0 提交，在 ``build/micropython/`` 下导出干净的 MicroPython 构建副本，再将 ``overlay/micropython/`` 应用到该副本，然后将每个 ``boards/<BOARD>/port/`` 投射到该副本的 ``ports/esp32/boards/<BOARD>/``。``lib/micropython`` 始终保持干净。

常用 idf.py 命令
----------------

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - 命令
     - 说明
   * - ``idf.py --board <BOARD> build``
     - 为某块开发板构建固件。
   * - ``idf.py --board <BOARD> app``
     - 为某块开发板构建应用。
   * - ``idf.py --board <BOARD> -p <PORT> app-flash``
     - 按需构建，并仅向配置的应用分区地址烧录应用。
   * - ``idf.py --board <BOARD> -p <PORT> flash``
     - 构建并烧录固件。
   * - ``idf.py --board <BOARD> -p <PORT> monitor``
     - 打开串口监视器。
   * - ``idf.py --board <BOARD> menuconfig``
     - 打开 menuconfig。
   * - ``idf.py --board <BOARD> -p <PORT> erase-flash``
     - 擦除 flash。
   * - ``idf.py --board <BOARD> clean``
     - 清理该板的构建输出。
   * - ``idf.py --board <BOARD> fullclean``
     - 删除所选开发板的完整构建目录。

.. _idf-usb-otg-flash:

通过 USB-OTG 自动进入下载模式
--------------------------------

如果板上已运行支持 CDC 自动下载的 ESP-VISION 固件，可以直接指定运行态 USB-OTG 串口执行 ``flash`` 或 ``app-flash``，无需按 BOOT，也无需安装 Node.js 或 ``esp-vision-device``。仓库根目录的 ``idf.py`` 扩展使用 ESP-IDF 环境中的 pySerial 和 esptool。

此功能适用于 ``ESP32_P4X_EYE``、``ESP32_S3_EYE``、``AtomS3R-M12``、``ESP32_S31_KORVO`` 和 ``ESP32_S31_MOSAICO``。已安装 Iris 布局的 Mosaico 请直接按 :ref:`iris-app-flash` 操作。

选择串口和烧录范围
~~~~~~~~~~~~~~~~~~

#. 连接开发板的 USB-OTG 设备口。关闭占用串口的 IDE、监视器等客户端，弹出板上已挂载的 USB 磁盘，保持 USB 线连接。
#. 在已激活的 ESP-IDF 环境中运行 ``python -m serial.tools.list_ports -v``。按产品名和序列号选择目标板，例如 ``ESP-VISION ESP32-P4X-EYE``。同一块板的 ``USB JTAG/serial debug unit`` 是另一个接口。连接多块同型号板时，用 ``-p`` 明确指定端口。
#. 在仓库根目录选择下列一条命令。示例使用普通分区布局的 P4X EYE，请将 ``/dev/ttyACM0`` 换成实际运行态串口。

**完整烧录** 会按当前构建的清单写入 bootloader、分区表和应用。

.. code-block:: bash

   idf.py --board ESP32_P4X_EYE -p /dev/ttyACM0 flash

**仅更新应用** 要求板上的分区布局和启动选择已经匹配。

.. code-block:: bash

   idf.py --board ESP32_P4X_EYE -p /dev/ttyACM0 app-flash

两条命令都会按需构建。扩展在写入前通过 CDC 的 DTR/RTS 信号请求进入 ROM，自动查找重新枚举的串口并核对芯片和出厂 MAC。默认硬复位后，扩展等待同一块板恢复运行。若要查看启动日志，可在命令末尾追加 ``monitor``，它会使用恢复后的端口。单独执行 ``monitor``、``build`` 或 ``erase-flash`` 不触发这套自动下载流程。

识别进度和排查问题
~~~~~~~~~~~~~~~~~~

.. list-table::
   :header-rows: 1
   :widths: 36 64

   * - 现象
     - 处理方法
   * - ``Waiting for ROM download``
     - 若原端口消失，扩展会将本次等待上限从 10 秒延长至 120 秒。保持原 USB 插座连接，等待同一设备重新枚举。Linux 上还需等待串口读写权限生效。
   * - ``Timed out waiting for ROM download``
     - 重新列出串口。若板子已进入 ROM，用 ``-p`` 指定当前下载端口重试。若仍在运行旧固件，按下方步骤手动进入 ROM。
   * - ``Reset disabled in sdkconfig``
     - 当前配置禁用了烧录前复位。手动进入 ROM 并指定下载端口，或在 ``menuconfig`` 中恢复烧录前复位。
   * - 提示板型、芯片或 MAC 不匹配
     - 扩展在写入前已停止。核对 ``--board``、``-p`` 和设备序列号，构建期间不要换板。
   * - 写入校验通过后等待运行态超时
     - 先检查启动日志和当前串口，确认目标应用是否启动并提供 USB CDC。必要时按 RESET，再核对固件版本。

空白设备、不支持自动下载的旧固件或主机无法识别 USB 描述符时，按住 BOOT，按下并松开 RESET，再松开 BOOT。重新列出端口，选择 ROM 下载端口。空白设备首次安装普通固件应使用 ``flash``。直接指定 ROM、USB-Serial-JTAG 或 UART 端口时沿用 IDF 原生烧录流程。接口识别与复位细节见 :ref:`usb-rom-handoff`。

.. _idf-app-flash:

仅烧录应用
----------

``app`` 和 ``app-flash`` 适用于所有受支持的开发板与 ESP-IDF 组合，包括未开启 Iris 的普通固件。``app-flash`` 从当前构建的分区表选择应用地址，不写入 bootloader、分区表、OTA 元数据或数据分区。板子必须已经具有匹配的布局和启动选择；该命令不会初始化空白设备或迁移分区。

以下示例适用于已安装匹配普通固件的 P4X EYE。将 ``PORT`` 设为运行态 USB-OTG CDC 端口或 ROM 下载端口，将 ``ESP_VISION_WORK_DIR`` 设为仓库外的可写目录，为该固件配置保留独立构建目录。

.. code-block:: console

   idf.py --board ESP32_P4X_EYE -B "$ESP_VISION_WORK_DIR/build/ESP32_P4X_EYE" \
     -p "$PORT" app-flash

普通构建的 ``flash`` 仍写入完整烧录清单。仅当 ``ESP_VISION_ENABLE_IRISFW=ON`` 时，根目录 ``flash`` 才自动选择 ``app-flash``；Mosaico 保留布局的应用地址为 ``0x210000``，其他配置不能沿用这一地址。Iris 专用的准备与验证流程见 :ref:`iris-app-flash`。

运行第一个脚本
--------------

烧录完成后，通过 REPL 连接并尝试相机功能。每个 :doc:`../api-reference/index` 模块页面都会链接到对应 API 的可运行 ``example/`` 脚本。
