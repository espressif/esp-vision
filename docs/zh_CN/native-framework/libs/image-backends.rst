图像算子后端清单
================

:link_to_translation:`en:[English]`

本清单覆盖 Libs 及其 Python 绑定公开的传统图像处理和特征检测，板型为 P4X-EYE、S31 Mosaico 和 S3 EYE。下文的默认值以板级固件配置为准。独立集成 Libs 时可以自行配置 Kconfig。只有调用参数、缓冲布局及任务条件均满足要求时，才实际进入硬件路径。

* **默认** 表示板级固件编译了硬件后端，符合条件的调用会使用它。
* **可选** 表示打开编译开关后，公开 Libs 接口可以派发到硬件。
* **C** 表示当前使用软件实现，具体区分 Libs 直写内核和私有上游后端。
* **诊断** 表示代码用于诊断，普通公开接口没有派发入口。

默认硬件路径
------------

传统 CV 的 PIE 内核由 Libs 自己实现，汇编负责像素计算，C 负责派发。P4 和 S31 共用 RISC-V 行内核，S3 使用 Xtensa CP3。符合条件的调用直接使用调用方缓冲区。申请图像时应按算子要求对齐基址、行步幅和所需工作区。S31 的 RISC-V PIE 要求任务固定在 CPU1。P4 和 S3 双核配置中的可迁移任务使用 C。

.. list-table::
   :header-rows: 1
   :widths: 31 27 25 35

   * - 算子
     - P4X-EYE、S31 Mosaico
     - S3 EYE
     - 仍使用 C 的条件
   * - AND、NAND、OR、NOR、XOR、XNOR
     - GRAY8 和 RGB565 双图默认走 PIE
     - GRAY8 和 RGB565 双图默认走 CP3
     - 标量、掩码、ROI 或向量条件外的像素段。
   * - 加、减、反向减、最小值、最大值、绝对差
     - GRAY8 和 RGB565 双图默认走 PIE
     - RGB565 默认走 CP3。GRAY8 使用 C。
     - 标量、带掩码算术和不满足条件的像素段。S3 尚使用独立的 GRAY8 C 实现。
   * - 单区间 GRAY8 转紧凑位图
     - 独立目标默认走 PIE。同地址压紧为可选。
     - 独立目标和符合安全压紧条件的同地址输入默认走 CP3。
     - 多区间、RGB565/LAB 条件、掩码、ROI 及过短或不对齐的行。
   * - GRAY8、RGB565 和 YUV422 紧凑转换
     - GRAY8 ↔ RGB565、YUYV/YVYU → GRAY8 或符合条件的 RGB565 默认走 PIE。
     - GRAY8 ↔ RGB565 默认走 CP3。
     - S3 任一基址或行步幅不满足 16 字节对齐时走 C。S3 的 YUV、奇数起点 YUV → RGB565、调色板和 Bayer 使用软件。
   * - 3×3 GRAY8 中值
     - 非零秩且符合条件的像素段默认走 PIE。
     - 第四秩且符合条件的像素段默认走 CP3。
     - S3 的其他秩、P4/S31 的零秩、位图和 RGB565 中值，以及不满足条件的后处理或布局。
   * - 3×3 腐蚀和膨胀，含开、闭、顶帽、黑帽中的对应步骤
     - 符合条件的 GRAY8 和 RGB565 像素段默认走 PIE。
     - 符合条件的 GRAY8 像素段默认走 CP3。RGB565 使用 C。
     - 位图、其他窗口尺寸、边界及不满足条件的像素段。有掩码时，硬件只处理符合条件的连续选中像素。
   * - 3×3 GRAY8 高斯
     - 对齐整帧的默认模糊使用 PIE。
     - C。
     - ROI、掩码、反锐化、非默认系数、较大窗口、边界和不满足条件的行。

可选硬件路径
------------

.. list-table::
   :header-rows: 1
   :widths: 29 32 39

   * - 算子
     - 接入方式
     - 保留软件默认的原因
   * - P4/S31 同地址 GRAY8 阈值
     - 可选 ``CONFIG_ESP_VISION_LIBS_THRESHOLD_INPLACE_PIE``。
     - 写入必须始终落在已读区域，只能在满足安全压紧条件的位图布局上使用。
   * - S3 整幅反相
     - 可选 ``CONFIG_ESP_VISION_LIBS_S3_INVERT_PIE``。P4/S31 使用 C。
     - C 已按机器字读写。每像素只需一次读写，CP3 对这类操作收益很小。
   * - P4/S31 的 GRAY8 半尺寸 AREA、灰度透明合成、实心矩形填充
     - 可选 ``CONFIG_ESP_VISION_LIBS_AREA_PIE``、``CONFIG_ESP_VISION_LIBS_DRAW_COMPOSITE_PIE``、``CONFIG_ESP_VISION_LIBS_DRAW_FILL_PIE``。
     - 硬件内核覆盖精确 2×2 平均或对齐像素段。其他倍率、格式、边界及短像素段由通用 C 路径覆盖。
   * - P4/S31 的灰度穷举模板匹配
     - 可选 ``CONFIG_ESP_VISION_LIBS_TEMPLATE_PIE``，加速内层点积。
     - 点积要求符合布局条件，且模板宽度是 16 的倍数。搜索、窗口统计和菱形搜索仍用 C。
   * - P4/S31 的 PPA 清零/填充、等倍率裁剪/直角变换和不透明 RGB565 合成
     - 可选 ``CONFIG_ESP_VISION_LIBS_PPA_FILL``、``CONFIG_ESP_VISION_LIBS_PPA_SRM``、``CONFIG_ESP_VISION_LIBS_PPA_BLEND``。
     - 对简单复制或填充，提交、缓存同步和等待的开销可能更大。硬件要求合规的对齐 PSRAM 缓冲，且目标至少有 64 KiB 像素。相机优先，工作期间回退软件。
   * - P4 JPEG 解码外设和 S3 AHB GDMA
     - P4 JPEG 解码提供私有诊断开关。S3 AHB GDMA 目前无公开 Libs 派发。
     - 公开解码维持软件 codec 的格式、输出和失败语义。S3 的通用传输暂无与相机和显示共享资源时可启用的所有权和缓存交接实现。

软件路径及保留的上游后端
------------------------

.. list-table::
   :header-rows: 1
   :widths: 34 34 42

   * - 算子
     - Libs 直接软件实现
     - 保留的依赖或原因
   * - 阈值、逐像素算术、颜色和像素访问
     - 像素访问、紧凑格式比较和算术、常见 GRAY1/GRAY8/RGB565 阈值布局、标量调色板和紧凑颜色转换。
     - 通用组合仍可能调用私有 imlib 渲染或滤波。Bayer → RGB565 内部裁剪使用私有 C 去马赛克行内核，颜色重建和边界处理仍在软件完成。
   * - 邻域滤波与边缘
     - 符合条件的均值、中值、众数、中点、形态学、3×3/5×5 灰度滤波及 GRAY8 Canny 采用有界行工作区，原地操作保留仍需读取的行。
     - 其他核、半径、格式及参数保留私有 imlib 滤波路径。现有 PIE 内核只覆盖指定邻域、量化及格式。
   * - 几何、绘制和掩码
     - 符合条件的紧凑裁剪、翻转、转置、同格式缩放、实心矩形、掩码及不透明或透明合成可直接处理。
     - 直接路径未覆盖的插值或绘制组合，以及复杂光栅化和文字等通用操作，按需调用私有 imlib。裁剪、调色板及透明度约束限制 PPA 覆盖。
   * - 统计和回归
     - 支持布局的直方图扫描和百分位、阈值及摘要查询有直接 C 实现。
     - 通用统计和回归仍使用私有 C 例程，可在兼容布局中借用输入。需要保留精确分箱、阈值和累加结果。
   * - 模板、色块、眼睛、直线、线段、圆、矩形、AprilTag、QR 和条码
     - 符合条件的模板搜索已有原生 C 路径。P4/S31 的点积可选 PIE。
     - 其他检测保留私有 imlib 算法。P4X-EYE 的条码由 ZXing 实现。候选生成、连通分量及几何拟合仍由软件处理。矩形兼容性单独跟踪。
   * - 编解码
     - 公开图像编解码使用软件 JPEG/BMP/PPM。PNG 解码由独立的构建开关控制。
     - JPEG/BMP/PPM 保留私有上游 codec。固件相机、预览和采集可通过各自的接口使用平台 JPEG，Libs codec 独立决定派发。

对齐、工作区和缓冲区重叠约束见 :doc:`usage`。Python 调用方预分配输出的用法见 :doc:`../../api-reference/image`。

板级 PIE 验收
-------------

在同一块实体板上显式运行 ``board_pie_probe``，A 关闭本板新增的四个 PIE 开关，B 打开这四个开关。沿用同一设备、USB 拓扑、时钟配置和固定输入。分别保存 A1、B1、B2、A2 的 JSON 输出及最终状态。

提取两次对应的 CI 构建。比较工具读取每个构建的 ``flasher_args.json``、``release-build-identity.json``、应用镜像、bootloader、分区表和有效 ``sdkconfig``（也接受 ``debug/sdkconfig``）。复核两次构建的源码差异，并在每次测试前独立核对板上实际写入的应用字节。运行以下比较命令。

.. code-block:: bash

   python3 tools/ci/compare_board_pie.py A1.jsonl B1.jsonl B2.jsonl A2.jsonl \
     --baseline-build "$BASELINE_BUILD" --candidate-build "$CANDIDATE_BUILD"

命令核对构建身份、计划中的配置变化和逐像素一致性，报告延迟门槛以及需要复核或重测的用例。链接表和目标端派发检查另行记录，分别用于确认内核可用条件及实际执行路径。
