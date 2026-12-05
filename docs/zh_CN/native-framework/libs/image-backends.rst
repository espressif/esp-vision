图像算子后端清单
================

:link_to_translation:`en:[English]`

本清单覆盖独立 Libs C API 的传统图像处理和特征检测。默认值取自 Libs 构建。固件集成时按板型选择配置。调用参数、缓冲布局及任务条件均满足要求时，才进入硬件路径。

* **默认** 表示 Libs 在指定芯片上构建硬件后端，符合条件的调用可使用该路径。
* **可选** 表示打开编译开关后，公开 Libs 接口可以派发到硬件。
* **C** 表示当前使用软件实现，具体区分 Libs 直写内核和私有上游后端。
* **诊断** 表示代码用于诊断，普通公开接口没有派发入口。

按芯片列出的向量派发
--------------------

传统 CV 的 PIE 内核由 Libs 自己实现，汇编负责像素计算，C 负责派发。P4 和 S31 共用 RISC-V 行内核，S3 使用 Xtensa CP3。符合条件的调用直接使用调用方缓冲区。申请图像时应按算子要求对齐基址、行步幅和所需工作区。S31 的 RISC-V PIE 要求任务固定在 CPU1。P4 和 S3 双核配置中的可迁移任务使用 C。

.. list-table::
   :header-rows: 1
   :widths: 31 27 25 35

   * - 算子
     - ESP32-P4、ESP32-S31
     - ESP32-S3
     - 仍使用 C 的条件
   * - AND、NAND、OR、NOR、XOR、XNOR
     - GRAY8 和 RGB565 双图默认走 PIE
     - 可选 ``CONFIG_ESP_VISION_LIBS_S3_BITWISE_PIE``，为 GRAY8 和 RGB565 双图启用 CP3。
     - 标量、掩码、ROI 或向量条件外的像素段。
   * - 加、减、反向减、最小值、最大值、绝对差
     - GRAY8 默认使用 PIE。RGB565 由 ``CONFIG_ESP_VISION_LIBS_RGB565_PIE`` 启用。
     - RGB565 可通过 ``CONFIG_ESP_VISION_LIBS_S3_PIXEL_PIE`` 启用 CP3。GRAY8 使用 C。
     - 标量、带掩码算术和不满足条件的像素段。S3 尚使用独立的 GRAY8 C 实现。
   * - 单区间 GRAY8 转紧凑位图
     - ``CONFIG_ESP_VISION_LIBS_THRESHOLD_PIE`` 默认启用，适用于独立目标。同地址压紧为可选。
     - ``CONFIG_ESP_VISION_LIBS_S3_PIXEL_PIE`` 可为独立目标及符合安全压紧条件的同地址输入启用 CP3。
     - 多区间、RGB565/LAB 条件、掩码、ROI 及过短或不对齐的行。
   * - GRAY8、RGB565 和 YUV422 紧凑转换
     - 可选 ``CONFIG_ESP_VISION_LIBS_CONVERSION_PIE``，覆盖 GRAY8 ↔ RGB565、YUYV/YVYU → GRAY8 和符合条件的 RGB565。
     - 可选 ``CONFIG_ESP_VISION_LIBS_S3_PIXEL_PIE``，为 GRAY8 ↔ RGB565 启用 CP3。
     - S3 任一基址或行步幅不满足 16 字节对齐时走 C。S3 的 YUV、奇数起点 YUV → RGB565、调色板和 Bayer 使用软件。
   * - 3×3 GRAY8 中值
     - ``CONFIG_ESP_VISION_LIBS_MEDIAN_PIE`` 可为非零秩且符合条件的像素段启用 PIE。
     - ``CONFIG_ESP_VISION_LIBS_S3_MEDIAN_PIE`` 可为符合条件的第四秩像素段启用 CP3。
     - S3 的其他秩、P4/S31 的零秩、位图和 RGB565 中值，以及不满足条件的后处理或布局。
   * - 3×3 腐蚀和膨胀，含开、闭、顶帽、黑帽中的对应步骤
     - ``CONFIG_ESP_VISION_LIBS_MORPHOLOGY_PIE`` 可为符合条件的 GRAY8 和 RGB565 像素段启用 PIE。
     - ``CONFIG_ESP_VISION_LIBS_S3_MORPHOLOGY_PIE`` 可为符合条件的 GRAY8 像素段启用 CP3。RGB565 使用 C。
     - 位图、其他窗口尺寸、边界及不满足条件的像素段。有掩码时，硬件只处理符合条件的连续选中像素。
   * - 3×3 GRAY8 高斯
     - 对齐整帧的默认模糊使用 PIE。
     - C。
     - ROI、掩码、反锐化、非默认系数、较大窗口、边界和不满足条件的行。

其他可选硬件路径
----------------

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
     - 其他检测保留私有 imlib 算法。启用 ``CONFIG_ESP_VISION_LIBS_BARCODE`` 后，Libs 使用 ZXing。候选生成、连通分量及几何拟合仍由软件处理。矩形兼容性单独跟踪。
   * - 编解码
     - 公开图像编解码使用软件 JPEG/BMP/PPM。PNG 解码由独立的构建开关控制。
     - JPEG/BMP/PPM 保留私有上游 codec。固件相机、预览和采集可通过各自的接口使用平台 JPEG，Libs codec 独立决定派发。

对齐、工作区和缓冲区重叠约束见 :doc:`usage`。
