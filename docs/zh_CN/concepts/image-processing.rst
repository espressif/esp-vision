图像处理
========

:link_to_translation:`en:[English]`

:doc:`../api-reference/image` 模块调用共享的 ``esp_vision_libs`` C API。OpenMV 的 ``imlib`` 算法作为私有后端维护在 ``components/esp_vision_libs/src/backends/imlib/`` 下。它们大致分为几类：点变换与几何变换、邻域滤波、统计分析，以及特征检测。本页说明每一类的作用与适用场景。

典型处理流水线
--------------

多数颜色跟踪或检测脚本都遵循以下处理流程：

.. blockdiag::

   blockdiag {
     orientation = portrait;

     capture    [label = "采集\nsensor.snapshot()"];
     preprocess [label = "预处理\n转换 / 降噪 / 归一化"];
     segment    [label = "分割\n二值化阈值"];
     analyze    [label = "分析\n色块 / 统计 / 特征"];
     output     [label = "标注或响应"];

     capture -> preprocess -> segment -> analyze -> output;
   }

预处理可以组合使用 :py:meth:`image.Image.to_grayscale`、:py:meth:`image.Image.gaussian` 和 :py:meth:`image.Image.histeq`；分割通常使用 :py:meth:`image.Image.binary`；分析阶段再使用 :py:meth:`image.Image.find_blobs`、:py:meth:`image.Image.get_statistics` 或特征检测器，随后由应用绘制结果或执行相应操作。

阈值化与分割
------------

:py:meth:`image.Image.binary` 通过把每个像素与一组颜色阈值比较，把图像转换为掩膜 （阈值为何用 LAB 表示见 :doc:`image-model`\ ）。只要像素落入 *任一* 阈值即为“有效”， 因此可同时跟踪多种颜色。配套的 :py:meth:`image.Image.find_blobs` 在相同阈值上运行 8 连通分量标记，为每个连通区域返回一个 :py:class:`image.blob`\ ，包含质心、外接框、 像素数、朝向，以及圆度、实心度等形状描述子。

邻域（卷积）滤波
----------------

这些方法用像素 ``(2*ksize+1)`` 方形邻域的某个函数来替换该像素：

- :py:meth:`image.Image.mean` —— 盒式平均；快速模糊。
- :py:meth:`image.Image.gaussian` —— 用帕斯卡三角（二项式）近似高斯核的加权平均； 标准降噪模糊。设 ``unsharp=True`` 则改为锐化。
- :py:meth:`image.Image.laplacian` —— 二阶导数边缘响应；设 ``sharpen=True`` 可叠加 回原图以增强边缘。
- :py:meth:`image.Image.morph` —— 应用任意整数卷积核。``mul`` 与 ``add`` 缩放并偏置 结果；``mul`` 默认为 ``1/sum(kernel)``\ ，以保持图像亮度。

它们都带有 ``threshold``/``offset``/``invert`` 关键字，可在一次遍历中把滤波变成 自适应阈值化操作。

秩滤波与保边滤波
----------------

秩滤波对邻域排序而非求平均，能在较少模糊边缘的前提下去噪：

- :py:meth:`image.Image.median` —— 取百分位（默认 0.5）值；对椒盐噪声效果极佳。
- :py:meth:`image.Image.mode` —— 取最常见值。
- :py:meth:`image.Image.midpoint` —— 在最小值与最大值之间按 ``bias`` 混合。
- :py:meth:`image.Image.bilateral` —— 同时按空间距离（``space_sigma``\ ）与颜色相似度 （``color_sigma``\ ）加权的高斯模糊，平滑平坦区域的同时保持边缘锐利。

形态学
------

:py:meth:`image.Image.erode` 与 :py:meth:`image.Image.dilate` 用方形结构元收缩或扩张 （通常为二值图像的）有效像素；:py:meth:`image.Image.open` 与 :py:meth:`image.Image.close` 组合二者以去除小噪点或填补小孔。``threshold`` 参数控制 需要多少个邻居为有效，从而推广了经典二值算子。

直方图与统计
------------

:py:meth:`image.Image.get_histogram` 按通道对像素值分箱；返回的 :py:class:`image.histogram` 可计算 Otsu 阈值（:py:meth:`image.histogram.get_threshold`\ ）、 百分位以及完整统计量。:py:meth:`image.Image.get_statistics` 一次返回均值、中位数、 众数、标准差、四分位数与最小/最大值，便于在运行时自动整定阈值。

特征检测
--------

更高层的检测器用于发现几何结构：

- :py:meth:`image.Image.find_lines` 与 :py:meth:`image.Image.find_circles` 使用霍夫 变换；其 ``threshold`` 是最小累加器分数，``*_margin`` 关键字用于合并近似重复的结果。
- :py:meth:`image.Image.find_line_segments` 使用 Edge Drawing Lines；其 ``threshold`` 是最小 Sobel 梯度幅值，``merge_distance`` 和 ``max_theta_diff`` 用于控制线段合并。
- :py:meth:`image.Image.find_rects` 定位四边形（适用于基准标记与屏幕）。
- :py:meth:`image.Image.find_qrcodes` 与 :py:meth:`image.Image.find_apriltags` 检测并解码相应的标记类型；在提供相机内参时，AprilTag 还能返回 6 自由度位姿。

.. only:: esp32p4

   P4X-EYE 和 P4X-Function-EV-Board 的标准固件启用 ZXing-C++ 条形码后端。 这些板型提供 :py:meth:`image.Image.find_barcodes`\ 。

.. note::

   本构建禁用了 OpenMV 中受 GPL 许可的代码路径（``OMV_NO_GPL=1``\ ），因此少量上游 算法被有意排除。Libs Kconfig 选择可选的原生能力，Python 再结合板级策略决定接口可用性。调用未启用的方法会抛出异常。
