display -- LCD 显示
===================

:link_to_translation:`en:[English]`

``display`` 模块驱动开发板上的 LCD。创建一个 :py:class:`ESP32Display`\ （别名为 ``display.Display``\ ），并用 :py:meth:`ESP32Display.write` 把图像帧送到屏幕。

摄像头预览
----------

.. code-block:: python

   import sensor, display

   sensor.reset()
   sensor.set_pixformat(sensor.RGB565)
   sensor.set_framesize(sensor.QVGA)

   lcd = display.ESP32Display()
   while True:
       lcd.write(sensor.snapshot(), fit=True)

使用 ``fit=True`` 时，源图像会缩放以适配屏幕，并沿用显示驱动的默认放置方式。显示对象应只创建一次并持续复用；重复创建对象会重新初始化屏幕资源。

复用 Image 绘制内容
-------------------

如果应用需要自行绘制图形，可以创建一个普通的 RGB565 图像缓冲区并重复更新，再传给 ``lcd.write()``：

.. code-block:: python

   import display, image

   lcd = display.Display()
   canvas = image.Image(lcd.width(), lcd.height(), image.RGB565)
   canvas.draw_rectangle(0, 0, canvas.width(), canvas.height(), color=(6, 8, 18), fill=True)
   canvas.draw_string(20, 20, "ESP-VISION", color=(255, 255, 255), scale=2)
   lcd.write(canvas, fit=False)

后续帧可以继续修改并复用同一个 ``Image``。显示驱动会将图像像素写入屏幕；图像无需分配在显示驱动的帧缓冲区中。

定位、缩放与裁剪
----------------

使用 ``x`` 和 ``y`` 设置显示位置，使用 ``x_scale`` 和 ``y_scale`` 显式缩放，并通过 ``roi`` 仅显示源图像中的指定区域：

.. code-block:: python

   img = sensor.snapshot()
   lcd.write(
       img,
       x=20,
       y=10,
       x_scale=0.5,
       y_scale=0.5,
       roi=(40, 30, 160, 120),
       fit=False,
   )

当 ``fit=False`` 时，输出由显式指定的位置和缩放比例控制。ROI 使用源图像坐标，格式为 ``(x, y, width, height)``；缩小 ROI 还可以减少送入显示链路的图像数据量。

异步输出
--------

SPI 输出要求 ESP-IDF 的 SPI 总线锁在后台传输完成后正确唤醒等待者。固件构建会检查这一前提；请使用与 CI 一致的 ESP-IDF v5.5.6，或包含等效修复的受支持 SDK。缺少该修复的驱动在 LCD worker 与 SPI 中断分属不同核心时可能停止响应。

``write()`` 会等待驱动停止访问本帧后返回。应用可以在 LCD 传输期间继续计算时，使用 ``write_async()``。该方法返回前已完成渲染并复制到原生缓冲区，返回后可以立即复用或释放源图像。

.. code-block:: python

   lcd = display.Display(worker_core=0)
   ticket = lcd.write_async(sensor.snapshot(), fit=True)
   try:
       while True:
           frame = sensor.snapshot()
           # 在上一帧传输期间采集、处理下一帧。
           frame.draw_cross(frame.width() // 2, frame.height() // 2)
           lcd.wait(ticket)
           ticket = lcd.write_async(frame, fit=True)
   finally:
       lcd.deinit()

返回的整数票据标识一次提交。最多允许一个待回收票据：在 ``wait()`` 或 ``flush()`` 确认上一提交前，再次调用 ``write_async()`` 会抛出 ``OSError(EBUSY)``，不会静默丢帧。成功回收后的票据不可再次使用。

``wait(ticket, timeout_ms=None)`` 等待指定提交并确认回收。``flush(timeout_ms=None)`` 等待当前提交；没有待完成提交时立即成功。有限等待超时会抛出 ``OSError(ETIMEDOUT)``，既不释放帧，也不消耗票据；可以再次等待或调用 ``flush()``。驱动错误通过 ``OSError`` 报告；DMA 可能继续读取的缓冲区保持占用，直到驱动确认传输结束。

``write()``、``clear()`` 和 ``deinit()`` 在改变显示资源前完成待处理提交。截屏会等待当前传输结束，并保留提交凭据。截屏后仍需照常调用 ``wait()`` 或 ``flush()`` 确认提交并获取可能的驱动错误。``deinit()`` 的清理等待预算为一秒；超时后服务继续持有原生资源，可再次尝试清理。需要确定清理时机时应显式调用 ``deinit()``；垃圾回收不能替代对活动传输的等待。

先调用 ``flush()``，再通过 ``set_worker_core(core)`` 改变 LCD worker 的核心。该操作不迁移 VM 或推理任务，无效或不可用的核心会被拒绝。迁核先创建新 worker，再释放原 worker，因此需要短暂容纳两个 worker 的内存。分配失败时抛出 ``OSError(ENOMEM)``，保留原 worker 及其核心，仍可正常写入；内存紧张时宜在构造时选定核心。选择核心前应测量完整应用负载；屏幕带宽和 CPU 竞争都可能限制并行收益。

``media_info()`` 报告配置核心、实际运行核心、栈大小与历史最小剩余栈，以及帧池存储和当前任务、lease 占用。这些数据描述显示服务本身，不代表整机内存或 CPU 使用率。

测量流水线性能
--------------

应分别测量 ``write_async()`` 与 ``wait()``：前者包含渲染及提交，后者仅包含剩余等待和确认回收。推理后 ``wait()`` 耗时很短，表示传输已大部分完成，不表示 LCD 传输本身变快。同样，``Model.predict()`` 耗时包含图像预处理、模型执行和 Python 结果转换，不能直接视为模型图执行时间。

在摄像头推理循环中，可在上一原生显示帧传输期间处理下一输入，再确认上一票据并提交下一输出。测量批次总时间时，应包含最后一次未完成传输。用相同静态输入验证数值一致性；实时摄像头比较可能涉及不同输入与检测数量。可复用测量脚本 ``tools/tests/display_media/python_media_segments.py`` 通过 ``VISION_SEGMENT_CASE`` 选择两类场景，并通过 ``VISION_TEST_MODEL_DIR`` 与 ``VISION_TEST_WORKER_CORE`` 指定模型目录和显示 worker 核心。

背光与资源释放
--------------

.. code-block:: python

   lcd = display.Display(backlight=80)
   print("panel:", lcd.width(), "x", lcd.height())
   lcd.backlight(30)
   lcd.clear()
   lcd.deinit()

背光值为 0 到 100 的百分比。应用永久释放显示设备时应调用 ``deinit()``；驱动反初始化后不得继续写入图像帧。

.. seealso::

   可运行示例：``example/06-Peripherals/01-Display/lcd_preview.py``\ 。

.. include:: _generated/display.rst
