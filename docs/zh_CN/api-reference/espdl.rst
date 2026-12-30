espdl -- 模型推理
=================

:link_to_translation:`en:[English]`

``espdl`` 模块在采集到的图像上运行 ESP-DL 的 ``.espdl`` 模型，并提供常见任务封装：目标检测（:py:class:`PedestrianDetect`\ 、:py:class:`ESPDet`\ 、:py:class:`YOLO11`\ ）、姿态估计（:py:class:`YOLO11nPose`\ ）、图像分类（:py:class:`ImageNetCls`\ ）和单目标追踪（:py:class:`NanoTrack`\ ），同时可通过 :py:class:`Model` 将 ESP-DL 原始输出 tensor 暴露给 Python。

Python 绑定在 PSRAM 中加载模型资产并预留 Libs 模型工作区。PSRAM 不足时抛出 ``MemoryError``。ESP-DL 后端管理的资源仍可使用内部 RAM。

Python VM 中已加载的 ESP-DL、NanoTrack 和 TFLite 模型共享 16 MiB 张量 arena 预算。NanoTrack 创建临时 template arena 时也检查当时可用的余额。加载模型时检查 PSRAM 至少保留 64 KiB，后端负责自己的分配要求。释放模型会归还其占用的 arena 预算。P4X-EYE 的 DMA 余量检查保护回退到内部 RAM 的显式图像工作区预留。

执行模式
-------------------

每个模型默认使用 ``"single_core"``。``Model``、``ESPDet``、``PedestrianDetect``、``YOLO11``、``YOLO11nPose`` 和 ``ImageNetCls`` 支持用 ``get_execution_mode()`` 查询及用 ``set_execution_mode(mode)`` 设置模式。请先通过 ``espdl.supports_execution_mode("auto")`` 查询支持情况。只有双核 ESP32-P4 和 ESP32-S3 构建允许 ESP-DL 自动选择并行算子。在 ESP32-S31 上设置 ``"auto"`` 会抛出 ``NotImplementedError``。在 ``detect_while()`` 返回之前，姿态回调不能读取或修改当前模型的执行模式。

按键确认单目标追踪
------------------

``espdl.NanoTrack`` 运行 NanoTrack V2 全 INT8 模型。将 ``models/nanotrack_v2/`` 中的三个 ``.espdl`` 文件复制到设备的 ``/sdcard/nanotrack_v2/`` 即可，本地量化实验保存在被忽略的 ``build/experiments/nanotrack-v2``，不包含在全新检出的仓库中。P4/S31 使用 ESP32-P4 导出物；本封装不接受混合 INT16 实验模型。S3 需要面向 S3 重新量化并单独验证。

原生实现与同步 Libs API 共用。构造时通过 MicroPython VFS 读取 search/head 资产，保留其不可变字节到 ``deinit()`` 或对象回收；模板路径作为 Python 对象保留。每次 ``init()`` 才通过 VFS 读取模板资产，把字节传给同步 Libs 初始化入口，并在成功或失败时释放模板字节。模板文件在 ``init()`` 时才必须存在，构造时不读取。``track()`` 仅保留目标特征及 search/head 模型。

``example/03-Machine-Learning/00-ESP-DL/nanotrack.py`` 默认显示中心 64x64 选框。将目标放入框内，按 BOOT 键（ESP32-P4X-EYE 和 P4 Function EV Board 均为 GPIO35）开始追踪；再次按键返回选框状态。丢失目标后保留原模板并继续局部搜索。相机图像按原尺寸显示，小屏幕只裁切中心区域，不缩放。可通过 ``BUTTON_PIN`` 和 ``BOX_SIZE`` 适配其他硬件或目标尺寸。推理在绘制标注前完成，避免图形进入模型输入。

示例使用可配置的 ``MATCH_THRESHOLD = 0.95``，画面上的 ``match`` 是模型匹配分数，不是目标身份正确的概率。

.. literalinclude:: ../../../example/03-Machine-Learning/00-ESP-DL/nanotrack.py
   :language: python
   :start-at: from machine import Pin

``init(image, roi)`` 缓存目标特征，然后释放模板模型；搜索模型和 head 常驻，重新框选时临时重载模板模型。同一次追踪使用尺寸不变、未绘制标注的 RGB565 或灰度图像。结果为 ``(x, y, w, h, score)``；低于阈值时返回 ``None``，不更新上一搜索状态。分数不能保证目标仍然可见。这是局部单目标追踪，不包含全局自动找回或网络权重训练。

原始输出 tensor
---------------

.. code-block:: python

   import sensor, espdl

   model = espdl.Model("/sdcard/custom.espdl", mean=(0, 0, 0), std=(255, 255, 255), letterbox=True)
   try:
       print("inputs:", model.inputs())
       print("outputs:", model.outputs())
       img = sensor.snapshot()
       outputs = model.predict(img)
       for name, tensor in outputs.items():
           _, shape, dtype, exponent, raw = tensor
           print(name, shape, dtype, exponent, len(raw))
   finally:
       model.deinit()

当内置任务封装不匹配模型输出布局时，可使用 :py:class:`Model`\ 。ESP-DL 仍负责图像预处理和推理；``predict()`` 返回原始输出 tensor，Python 代码再执行模型相关解码。``inputs()`` 和 ``outputs()`` 返回 ``TensorInfo`` 元组 ``(name, shape, dtype, exponent)``。``predict()`` 返回按输出 tensor 名称索引的 ``RawTensor`` 元组 ``(name, shape, dtype, exponent, bytes)``。应根据 ``dtype`` 解包原始字节，应用 ESP-DL 的二次幂 ``exponent`` 量化比例，再执行 sigmoid、框解码、NMS、softmax 或 top-k 选择等逻辑。若启用 ``letterbox=True``，将坐标映射回源图像前需要先去除模型输入中的 padding。

使用 PP-OCRv6 识别文字时，``model.recognize_ctc(line, charset)`` 在 Libs 中完成推理和贪心 CTC 解码。请先将 RGB565 文本行转正、缩放并填充到模型输入尺寸，归一化和通道顺序与 ``predict()`` 保持一致。模型应只有一个有符号 INT8 输出，使用 2 的幂量化，末维为类别数。``charset`` 中每类占四字节。第零条表示空白，后续每条为一个 UTF-8 字符，末尾用零补齐。

返回值为 ``(文本, 平均置信度)``，没有字符时返回 ``("", 0.0)``。该方法省去向 Python 复制输出张量的开销。需要原始张量或自定义解码时继续使用 ``predict()``。兼容旧固件时可先检查 ``hasattr(model, "recognize_ctc")``。

目标检测
--------

.. code-block:: python

   import sensor, espdl

   det = espdl.ESPDet("/sdcard/espdet_pico_224_224_face.espdl", score=0.5, nms=0.7)
   try:
       img = sensor.snapshot()
       for x, y, w, h, score, category in det.detect(img):
           img.draw_rectangle(x, y, w, h, color=(255, 0, 0), thickness=2)
           img.draw_string(x, max(0, y - 12), "%.2f:%d" % (score, category))
   finally:
       det.deinit()

``score`` 用于过滤低置信度候选框，``nms`` 用于控制重叠检测框的抑制。检测坐标会映射回输入图像，可直接用于绘图。模型应加载一次并在多帧之间复用；``deinit()`` 会释放模型权重和中间缓冲区。

PicoDet
-------

PicoDet 是仓库自带行人模型采用的检测器家族。它的 anchor-point 输出 tensor 由 ESP-DL 的 Pico 后处理器解码，输出布局与 ESPDet、YOLO11 不同。

PedestrianDetect
----------------

:py:class:`PedestrianDetect` 是仓库自带 224x224 PicoDet 行人模型的 Python API。它使用该模型的预处理默认值，并返回标准检测元组：

.. code-block:: python

   det = espdl.PedestrianDetect(
       "/sdcard/pedestrian_detect/pedestrian_detect_pico.espdl",
       score=0.7,
       nms=0.5,
   )

图像分类
--------

.. code-block:: python

   import espdl, image

   img = image.Image("/sdcard/cat.jpg").to_rgb565(copy=True)
   classifier = espdl.ImageNetCls(
       "/sdcard/imagenet_cls_mobilenetv2_s8_v1.espdl",
       topk=5,
       score=0.0,
   )
   try:
       for label, score in classifier.classify(img):
           print(label, "%.4f" % score)
   finally:
       classifier.deinit()

分类结果按照分数降序返回最多 ``topk`` 个 ``(label, score)`` 元组，仅包含分数严格大于配置阈值的结果。必要时应将文件图像转换为 RGB565，确保输入格式可被封装层接受。

姿态估计
--------

.. code-block:: python

   pose = espdl.YOLO11nPose("/sdcard/espdet_yolo11n_pose_160_160_coco.espdl", score=0.35, topk=5)
   try:
       img = sensor.snapshot()
       for x, y, w, h, score, category, keypoints in pose.detect(img):
           img.draw_rectangle(x, y, w, h, color=(255, 0, 0))
           for px, py in keypoints:
               if px > 0 and py > 0:
                   img.draw_circle(px, py, 2, color=(0, 255, 0), fill=True)
   finally:
       pose.deinit()

每个姿态结果包含 17 个 COCO 关键点。置信度低于 0.5 的关键点会返回为 ``(0, 0)``，绘图或计算关节几何关系前应将其跳过。

启用外部 RAM 任务栈的双核 ESP32-P4 固件支持 ``pose.detect_while(img, service)``，返回值与 ``detect(img)`` 相同。固件先复制输入，再把原生推理交给另一核。等待期间虚拟机会调用无参函数 ``service()``。回调应尽快返回，可以复用原图缓冲区。固件忽略回调返回值，调用次数不固定。320×240 RGB565 快照需要 153,600 字节，另需结果存储空间。模型复用这块 PSRAM，直到调用 ``deinit()``。共享工作任务保留 16 KiB 栈供后续调用。

请在虚拟机主任务中调用，同一时间只能运行一次带回调的检测。对正在检测的对象调用 ``detect()``、``set_thresholds()`` 或 ``deinit()`` 会抛出 ``RuntimeError``。回调异常或中断会在原生任务结束后重新抛出。快照分配失败会在首次回调前抛出 ``MemoryError``。跨平台代码可用 ``hasattr(pose, "detect_while")`` 检查支持情况，其他平台继续调用 ``pose.detect(img)``。

运行时调整阈值
--------------

.. code-block:: python

   det.set_thresholds(score=0.65, nms=0.6)

无需重新加载模型即可修改阈值，适合应用根据光照、距离或场景目标密度的变化进行动态调整。

结果元组
--------

- TensorInfo：``(name, shape, dtype, exponent)``
- RawTensor：``(name, shape, dtype, exponent, bytes)``
- 检测：``(x, y, w, h, score, category)``
- 姿态：``(x, y, w, h, score, category, keypoints)``\ ，含 17 个 COCO 关键点
- 分类：``(label, score)``
- 追踪：``(x, y, w, h, score)``，低于匹配阈值时为 ``None``

.. seealso::

   :doc:`../concepts/ai-inference` 介绍 ESP-DL 推理流程、``.espdl`` 格式、量化以及 前后处理。部署新模型请参见 :doc:`../how-to/add-model`\ 。

   可运行示例：``example/03-Machine-Learning/00-ESP-DL``\ （行人检测、ESP-DL 原始输出解码、ESPDet、YOLO11、姿态、ImageNet 分类、BOOT 按键确认的 NanoTrack 追踪）。

.. include:: _generated/espdl.rst
