验证原生 Runtime
======================================================================

:link_to_translation:`en:[English]`

使用现有原生 ``examples/all_in_one``，显式选择模型组。例程提供合成 RGB565/tensor 输入与只读 ROM VFS，不访问 FAT/SD。模型执行不代表准确率，缺少资产、推理失败或日志截断不能计为通过。

先完成实现，再固定候选统一定向验证。维护的 ``test_vision_runtime.py`` 与 ``test_vision_runtime_adapters.py`` 覆盖准入/归还、结果发布、清理重试、生命周期、后端选择与模型投影。FreeRTOS/Libs 主机替身证明这些合同，不证明物理 DMA 或真实模型执行。

在合适 IDF 环境中运行 ``tools/ci/build_vision_component_consumer.py --profile runtime --workspace <work> --build-dir <build> --target esp32p4``，将实际 Runtime/Libs 归档安装到独立 C11/C++17 应用。工具核对安装哈希、私有依赖方向与 ELF 无解释器符号。``all-in-one`` profile 从这些包构建原有模型例程，资产要求见例程 README。

真机验收记录源码/固件/ELF 身份、SDK 与后端版本、板卡身份、资产/输入哈希和原始输出。按已安装应用分区容量分组资产，匹配布局与启动配置后仅更新应用。不格式化或静默扩大分区。核对 ``CASE_PASS``、``MANUAL_PASS``、``SWITCH_PASS``、accepted/released 计数和最终状态。每次切换还核对 ``STALE_OFFER_PASS``，确认旧 epoch 的输入被拒绝后仍归调用方。按所选计划覆盖 submit/latest、阶段/ROI 结果、跟踪播种、切换和清理，明确未覆盖组与后续板卡。

固定候选后运行最终支持板卡/IDF CI 矩阵，不在每次修改后本地重复。运行中、跳过和取消均不算通过。硬件证据仅适用于记录的候选及所选机制/模型。

实板验收
--------

使用同一安装命令构建 ``runtime-target`` 方案。应用从只读 ROM VFS 加载固定的 Sine TFLite 模型，将三次整数推理结果与独立参考值比较。另跑十轮队列测试，检查拒绝准入、STOP 前的显式取消、替换、释放回调中的管理调用、输入归还以及停止和重启。每轮记录停止耗时，并采集创建前与销毁后的空闲堆。Arena 探测使用最大连续可用块推算对齐后的预算，上限为 16 MiB，并预留分配和模型元数据所需空间。

CI 在 P4、S3 和 S31 上构建 ``native_runtime_target_app``，在 P4 上构建 ``native_runtime_all_in_one``。可通过 ``ESP_VISION_NATIVE_TARGET`` 选择芯片。这些作业提供镜像及安装回执。实板先核对已安装的 bootloader、缓存和分区布局，再只写入与之匹配的应用镜像，采集从启动到最终状态的控制台输出。在对应测试记录中填写板卡和接口。

使用 ``tools/ci/check_native_runtime_target.py``，传入应用镜像、安装回执、控制台日志、板卡标识、完整源码 SHA、芯片和方案。工具核对当前运行的 ELF 指纹、应用描述符和构建回执，检查场景次数和整数结果，并生成 JSON 与 JUnit。五模型 ``all-in-one`` 回执须有十次模型用例、六次手动输入、九次切换和旧输入拒绝、两阶段 ROI 以及 72 次准入和归还。``runtime-target`` 回执包含十轮队列、十次显式取消、二十次 STOP 取消、三轮 Sine 以及 63 次准入和归还。P4X-EYE 验收五模型与队列场景，S3-EYE、S31 Mosaico 分别验收小型 Runtime 应用和 Sine。

实板回执使用 ``--evidence physical``，并提交同一次操作中采集的记录。

#. 用 ESP-VISION CLI 检查已连接的固件，保存身份 JSON。保存 ``esp32.Partition(esp32.Partition.RUNNING).info()`` 的运行分区元组。将这些文件、应用、构建回执、sdkconfig 和选定控制台设备交给 ``tools/ci/prepare_native_runtime_target.py``，生成准备回执和原始 tty 枚举。P4X-EYE 使用 USB Serial/JTAG。S3-EYE 和 S31 Mosaico 在替换固件前接好 UART0。外接 UART 转接器的板卡对应关系由操作者现场确认。
#. 写入后，使用 ``esptool verify-flash`` 或回读 SHA-256 核对应用字节，保存核对日志。采集测试控制台输出，并对该控制台端点执行 ``udevadm info --query=property --name <console>``，另存采集时的枚举。
#. 写入操作回执 JSON。将 ``schema_version`` 设为 1，填写 ``operator``、``board_id``、准备回执中的完整 ``console`` 对象和 ``verified_app_sha256``。``flash_verification`` 填 ``esptool-verify-flash`` 或 ``readback-sha256``。另填写 ``preparation_receipt_sha256``、``capture_interface_sha256``、``flash_verification_log_sha256`` 和 ``log_sha256``。
#. 分别向核对工具传入 ``--identity-receipt``、``--preparation-receipt``、``--operator-receipt``、``--interface-receipt``（采集时的枚举）及 ``--flash-verification-log``。随原始证据保留准备时的枚举和运行分区 JSON。通过且 ``physical_qualification`` 为真才计实板验收。QEMU 和其他离线运行使用 ``--evidence diagnostic``，计为诊断覆盖。
