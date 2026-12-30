image -- 图像处理
=================

:link_to_translation:`en:[English]`

``image`` 模块提供 :py:class:`Image` 对象以及基于 OpenMV ``imlib`` 的视觉算法： 绘图、格式转换、滤波、颜色/色块分析，以及特征检测（直线、线段、圆、矩形、二维码、 AprilTag）。编解码流类型 :py:class:`imageio.ImageIO` 见 :doc:`imageio`\ 。

.. only:: esp32p4

   :py:meth:`image.Image.find_barcodes` 需要 ZXing-C++ 条形码后端。P4X-EYE 和 P4X-Function-EV-Board 的标准固件已启用该后端。各板支持情况见 :doc:`板型支持表 <../target-support/index>`\ 。

绘图与颜色色块追踪
------------------

.. code-block:: python

   import sensor

   sensor.reset()
   sensor.set_pixformat(sensor.RGB565)
   sensor.set_framesize(sensor.QVGA)
   sensor.skip_frames(time=1000)

   img = sensor.snapshot()
   img.draw_rectangle(10, 10, 50, 50, color=(255, 0, 0))
   thresholds = [(30, 100, 15, 127, 15, 127)]
   for blob in img.find_blobs(thresholds, pixels_threshold=80, area_threshold=80):
       img.draw_rectangle(blob.rect(), color=(255, 0, 0), thickness=2)
       img.draw_cross(blob.cx(), blob.cy(), color=(0, 255, 0))

RGB565 阈值包含六个 LAB 范围值：``(L_min, L_max, A_min, A_max, B_min, B_max)``。``pixels_threshold`` 会过滤匹配像素过少的区域，``area_threshold`` 会过滤外接矩形面积过小的区域。色块坐标以源图像像素为单位，可直接传给绘图方法。

只要传入 ``threshold_cb`` 或 ``merge_cb``，``find_blobs()`` 就会临时复制一份完整的源图像，即使指定的 ROI 只覆盖其中一部分。回调中应将源图像和底层缓冲区视为只读。如上例所示，请在 ``find_blobs()`` 返回后再绘制标记。

在回调中对源图像调用 ``set_pixel()`` 等操作会立即抛出 ``RuntimeError``。如果通过其他方法或共享缓冲区改动源图像，``find_blobs()`` 检测到改动后会还原图像并抛出 ``RuntimeError``。如果回调本身已抛出异常，则优先传递原异常。若外部缓冲区地址改变或长度不足，图像会保留备份副本，外部缓冲区的长度保持不变。

滤波与二值分割
--------------

.. code-block:: python

   sensor.set_pixformat(sensor.GRAYSCALE)
   img = sensor.snapshot()
   img.gaussian(1)
   img.binary([(80, 255)])
   img.erode(1)
   img.dilate(1)
   img.flush()

``gaussian()`` 在阈值处理前抑制高频噪声。``binary()`` 将匹配的灰度值转换为有效二值，随后先腐蚀再膨胀可去除孤立像素并恢复主体区域。这些方法会原地修改图像。

二维码识别
----------

.. code-block:: python

   sensor.set_pixformat(sensor.GRAYSCALE)
   img = sensor.snapshot()
   for code in img.find_qrcodes():
       img.draw_rectangle(code.rect(), color=255, thickness=2)
       print(code.payload())

``find_qrcodes()`` 返回二维码的几何信息和解码内容。灰度输入通常可以降低处理开销；如果二维码只会出现在画面的固定区域，还可以指定较小的 ROI。

直线、线段与圆检测
------------------

.. code-block:: python

   img = sensor.snapshot()
   for line in img.find_lines(threshold=1400, theta_margin=25, rho_margin=25):
       img.draw_line(line.line(), color=255, thickness=2)

   for segment in img.find_line_segments(threshold=50, merge_distance=10):
       img.draw_line(segment.line(), color=255, thickness=2)

   for circle in img.find_circles(threshold=2500, r_min=8, r_max=80, r_step=4):
       img.draw_circle(circle.x(), circle.y(), circle.r(), color=255, thickness=2)

``find_lines()`` 和 ``find_circles()`` 使用霍夫累加器阈值。``find_line_segments()`` 使用 Edge Drawing Lines 检测器，其中 ``threshold`` 是用于产生并追踪边缘的最小 Sobel 梯度幅值，``merge_distance`` 用于合并邻近线段。提高阈值可减少较弱的检测结果；限制半径范围、ROI 或图像分辨率可以降低计算量，并通常能够提升稳定性。

当一条边的梯度样本不足以细化时，\``find_rects()`` 保留原始角点。两个候选重叠时，优先保留所有边均完成细化的候选。

复用目标图像
------------

对重复的灰度或 RGB565 变换，可以先分配一个目标图像。``to_grayscale()``、``to_rgb565()``、``copy()``、``crop()`` 和 ``scale()`` 的 ``out`` 参数会直接写入并返回该目标图像。提供 ``out`` 时，以它指定输出位置。

.. code-block:: python

   import image

   gray = image.Image(rgb.width(), rgb.height(), image.GRAYSCALE)
   rgb.to_grayscale(out=gray)

源和目标的像素区间必须分离。目标必须可写，且尺寸和像素格式与结果一致。该路径支持最近邻裁剪、缩放及紧密排列的灰度与 RGB565 转换，通道、透明度和调色板须使用默认值。每次调用会更新同一目标的像素。也可通过 ``Image(width, height, pixel_format, buffer=pixels)`` 提供自己的缓冲区，图像使用期间请保持该缓冲区大小不变。

对 ``image.YUV422`` 输入，``to_grayscale(out=gray)`` 和 ``to_rgb565(out=rgb)`` 支持不缩放的最近邻裁剪。使用默认通道和透明度，关闭调色板、镜像和转置。目标图像须独立且尺寸匹配 ROI。

对基线 JPEG 输入，``to_grayscale(out=gray)`` 和 ``to_rgb565(out=rgb)`` 可将整张图像解码到尺寸相同的独立目标图像。请使用默认变换参数，不裁剪、缩放、旋转或镜像，也不使用调色板。

YUYV 按 Y0、Cb、Y1、Cr 存储，YVYU 按 Y0、Cr、Y1、Cb 存储。旧版本颠倒了两个色度通道。升级时请移除应用中用于补偿的 Cb/Cr 交换，或设置 ``CONFIG_ESP_VISION_LIBS_LEGACY_YUV422_CHROMA=y`` 重新构建以保留旧颜色。开关影响交错存储的 YUV 图像的像素读取、RGB 转换、渲染及 JPEG 编码。原始字节拷贝、裁剪相位、灰度及单值颜色转换不变。

在 ESP32-P4 上，不缩放、同格式的灰度或 RGB565 最近邻拷贝到分离输出时，支持组合使用 ``HMIRROR``、``VFLIP`` 和 ``TRANSPOSE``。例如 ``img.copy(hint=image.TRANSPOSE, out=dst)`` 要求目标的宽高互换。PPA SRM 为可选项，硬件不可用或对齐不满足时使用软件实现。

输入为不缩放的灰度图或二值图时，``to_rgb565(color_palette=palette, out=destination)`` 可以直接写入预分配的 RGB565 目标。调色板须为 256 像素的 RGB565 图像，目标尺寸须匹配所选 ROI，并使用默认通道和透明度。

对于左右边缘均位于源图像内部且不缩放的 Bayer 裁剪，``to_rgb565(roi=roi, out=destination)`` 直接写入按 16 位对齐的 RGB565 目标。请使用最近邻插值、默认通道和透明度，并关闭调色板、镜像和转置。

普通整帧灰度与 RGB565 转换在 ``copy=True`` 时拥有独立的像素缓冲区。图像释放后，其 ``bytearray()`` 和内存视图仍能保留这份像素。等长写入会更新共享像素。改变该 bytearray 的长度会使它与图像分离。

编码并保存图像
--------------

.. code-block:: python

   import image

   img = sensor.snapshot()
   jpg = img.to_jpeg(quality=85, subsampling=image.JPEG_SUBSAMPLING_420)
   jpg.save("/sdcard/snapshot.jpg")
   print("encoded bytes:", jpg.size())

要跨帧复用 JPEG 存储，在采集循环前分配 bytearray。对整帧 GRAYSCALE 或 RGB565 调用 ``to_jpeg()`` 或别名 ``compress()``，将该缓冲或可写字节 memoryview 传给 ``out``。方法返回已编码字节数，保留源图像及目标缓冲未使用的尾部。缓冲必须非空且与源图像分离。容量不足时抛出 ``ValueError``，缓冲内容不变。按应用选择容量并处理溢出，在下次复用前消费有效字节。省略 ``out`` 时沿用原有的原地操作及 ``copy=True`` 行为。

.. code-block:: python

   storage = bytearray(128 * 1024)
   for _ in range(10):
       frame = sensor.snapshot()
       n = frame.to_jpeg(quality=40, out=storage)
       print(n)

主 VM 任务使用独立于预览的编码暂存区，最多保留 1 MiB DMA 输出和 128 KiB 软件暂存，编码器释放时清理。更大的暂存区在本次调用后释放。

JPEG quality 用于权衡编码体积与图像细节，4:2:0 色度抽样通常可以得到更小的彩色图像。保存图像前，目标文件系统必须已经挂载且可写。

``Image(path)`` 可以将基线和渐进式 JPEG 载入为压缩图像，并保留原始编码字节。需要访问解码像素的操作要求 JPEG 模式受固件解码器支持。``Image.save(path)`` 支持将二值、灰度、RGB565、Bayer 和 YUV422 图像保存为 JPEG。

保存为 JPEG 时，``roi=(x, y, w, h)`` 指定要编码的区域。整图保存已有 JPEG 会保留原始字节。裁剪已有 JPEG 时，固件先解码再按指定质量重新编码。若解码失败，目标文件保持不变。

ESP32-S3 使用软件解码。ESP32-P4 和 ESP32-S31 默认优先对兼容的基线 JPEG 使用硬件解码，包括灰度 JPEG 转灰度和常见彩色 JPEG 转 RGB565。不兼容的图像、彩色转灰度和硬件失败会转用软件解码。两种解码结果可能存在像素差异。需要复现软件像素值时可在编译时关闭 ``CONFIG_ESP_VISION_LIBS_HW_JPEG_DECODER``。

JPEG 转换为灰度或查找调色板时使用 JPEG 解码得到的亮度值。指定 ``rgb_channel`` 时，从解码后的彩色图像中提取相应通道。

大多数原地操作的方法会返回图像本身，因此可以链式调用： ``img.to_grayscale().gaussian(1).binary([(128, 255)])``\ 。

.. seealso::

   关于这些方法背后的原理，参见 :doc:`../concepts/image-model`\ （像素格式、 色彩空间、帧缓冲）与 :doc:`../concepts/image-processing`\ （滤波、阈值化、 特征检测）。

   可运行示例：``example/02-Image-Processing``\ （绘图、滤波、颜色追踪、帧差分）、``example/04-Barcodes``\ （二维码）与 ``example/05-Feature-Detection``\ （AprilTag、直线、线段、圆）。

.. include:: _generated/image.rst
