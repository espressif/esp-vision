原生 Libs C/C++ 参考
====================

:link_to_translation:`en:[English]`

本参考从公共 C 头文件生成。布局、所有权和输出处理见 :doc:`usage`。``esp_vision_libs.h`` 引入始终可用的核心接口和构建已启用的操作族。需要单独使用某个值类型时，可以直接引入对应的专用头。调用可选操作前，检查相应的 ``ESP_VISION_LIBS_HAS_*`` 宏并查询 ``esp_vision_libs_get_capabilities()``。

头文件与功能开关
----------------

表中开关省略 ``ESP_VISION_LIBS_`` 前缀。可选头文件位于 ``esp_vision_libs/``。PNG 解码还需要 ``HAS_PNG_DECODE``。

.. list-table::
   :header-rows: 1
   :widths: 45 23 32

   * - 头文件
     - 声明开关
     - 用途
   * - ``esp_vision_libs_types.h``
     - 始终可用
     - 共享值类型、图像描述符和借用视图转换
   * - ``esp_vision_libs_context.h``
     - 始终可用
     - Context、能力查询与预算，包含共享类型
   * - ``image/types.h``
     - 类型始终可用
     - 图像配置和值类型
   * - ``image/transform.h``
     - ``HAS_IMAGE``
     - 像素访问、颜色转换、裁剪、缩放与变换
   * - ``image/filter.h``
     - ``HAS_IMAGE``
     - 滤波、阈值与形态学
   * - ``image/math.h``
     - ``HAS_IMAGE``
     - 算术和逻辑运算
   * - ``image/draw.h``
     - ``HAS_IMAGE``
     - 绘制与画布遮罩
   * - ``image/statistics.h``
     - ``HAS_IMAGE``
     - 直方图、统计和回归
   * - ``image/codec.h``
     - ``HAS_CODEC``
     - 探测、解码、编码与 JPEG 辅助接口
   * - ``model/tensor.h``
     - 类型始终可用
     - 数据类型、量化与张量元数据
   * - ``model/model.h``
     - ``HAS_INFERENCE``; 性能剖析： ``HAS_ESPDL``
     - 模型生命周期、运行模式与张量或图像推理
   * - ``task/results.h``
     - 类型始终可用
     - 推理记录与调用方缓冲区
   * - ``task/blob.h``
     - ``HAS_FEATURES``
     - 色块、回调和直方图
   * - ``task/geometry.h``
     - ``HAS_FEATURES``
     - 直线、线段、圆及矩形
   * - ``task/tag.h``
     - ``HAS_FEATURES``
     - AprilTag 及可选位姿
   * - ``task/template.h``
     - ``HAS_FEATURES``
     - GRAY8 模板匹配与眼睛定位
   * - ``task/barcode.h``
     - QR: ``HAS_FEATURES``; 1D: ``HAS_BARCODE``
     - QR 字节及 Code 128、EAN/UPC 的 UTF-8 HRI
   * - ``task/classification.h``
     - ``HAS_INFERENCE``
     - ImageNet 分类
   * - ``task/detection.h``
     - ``HAS_ESPDL``
     - ESPDet、行人检测与 YOLO11
   * - ``task/pose.h``
     - ``HAS_ESPDL``
     - COCO17 姿态与关键点
   * - ``task/ocr.h``
     - ``HAS_ESPDL``
     - DB 区域、CTC 文本与原始张量
   * - ``task/tracking.h``
     - ``HAS_TRACKING && HAS_ESPDL``
     - 有状态的 NanoTrack

共享类型与 Context
------------------------------

``esp_vision_libs_types.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: esp_vision_libs_types.h
   :project: esp_vision_libs

``esp_vision_libs_context.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: esp_vision_libs_context.h
   :project: esp_vision_libs

图像操作
----------------

``esp_vision_libs/image/types.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: image/types.h
   :project: esp_vision_libs

``esp_vision_libs/image/transform.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: image/transform.h
   :project: esp_vision_libs

``esp_vision_libs/image/filter.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: image/filter.h
   :project: esp_vision_libs

``esp_vision_libs/image/math.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: image/math.h
   :project: esp_vision_libs

``esp_vision_libs/image/draw.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: image/draw.h
   :project: esp_vision_libs

``esp_vision_libs/image/statistics.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: image/statistics.h
   :project: esp_vision_libs

``esp_vision_libs/image/codec.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: image/codec.h
   :project: esp_vision_libs

模型与张量
------------------

``esp_vision_libs/model/tensor.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: model/tensor.h
   :project: esp_vision_libs

``esp_vision_libs/model/model.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: model/model.h
   :project: esp_vision_libs

视觉任务
------------

``esp_vision_libs/task/results.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: task/results.h
   :project: esp_vision_libs

``esp_vision_libs/task/blob.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: task/blob.h
   :project: esp_vision_libs

``esp_vision_libs/task/geometry.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: task/geometry.h
   :project: esp_vision_libs

``esp_vision_libs/task/tag.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: task/tag.h
   :project: esp_vision_libs

``esp_vision_libs/task/template.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: task/template.h
   :project: esp_vision_libs

``esp_vision_libs/task/barcode.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: task/barcode.h
   :project: esp_vision_libs

``esp_vision_libs/task/classification.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: task/classification.h
   :project: esp_vision_libs

``esp_vision_libs/task/detection.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: task/detection.h
   :project: esp_vision_libs

``esp_vision_libs/task/pose.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: task/pose.h
   :project: esp_vision_libs

``esp_vision_libs/task/ocr.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: task/ocr.h
   :project: esp_vision_libs

``esp_vision_libs/task/tracking.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: task/tracking.h
   :project: esp_vision_libs
