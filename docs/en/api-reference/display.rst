display -- LCD Output
=====================

:link_to_translation:`zh_CN:[中文]`

The ``display`` module drives the board LCD. Construct one :py:class:`ESP32Display` (aliased as ``display.Display``) and push frames to it with :py:meth:`ESP32Display.write`.

Camera Preview
--------------

.. code-block:: python

   import sensor, display

   sensor.reset()
   sensor.set_pixformat(sensor.RGB565)
   sensor.set_framesize(sensor.QVGA)

   lcd = display.ESP32Display()
   while True:
       lcd.write(sensor.snapshot(), fit=True)

With ``fit=True``, the source image is scaled to fit the panel while preserving the display driver's default placement behavior. Create the display once and reuse it; repeatedly constructing the object reinitializes panel resources.

Drawing into a Reusable Image
-----------------------------

For application-generated graphics, allocate a regular RGB565 image buffer once, update it, and pass it to ``lcd.write()``:

.. code-block:: python

   import display, image

   lcd = display.Display()
   canvas = image.Image(lcd.width(), lcd.height(), image.RGB565)
   canvas.draw_rectangle(0, 0, canvas.width(), canvas.height(), color=(6, 8, 18), fill=True)
   canvas.draw_string(20, 20, "ESP-VISION", color=(255, 255, 255), scale=2)
   lcd.write(canvas, fit=False)

Keep and redraw the same ``Image`` when producing later frames. The display driver copies its pixels to the panel; the image does not need to be allocated in the driver's framebuffer.

Position, Scale, and Crop
-------------------------

Use ``x`` and ``y`` for placement, ``x_scale`` and ``y_scale`` for explicit scaling, and ``roi`` to display only a source region:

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

When ``fit=False``, the explicit position and scale values control the output. The ROI is expressed in source-image coordinates as ``(x, y, width, height)``; reducing the ROI also reduces the amount of image data sent to the display pipeline.

Asynchronous output
-------------------

SPI output requires an ESP-IDF SPI bus-lock implementation that wakes a pending owner after background transfers finish. Firmware builds check this prerequisite; use the CI-pinned ESP-IDF v5.5.6 or another supported SDK containing the equivalent fix. Older implementations can stall when the LCD worker and SPI interrupt run on different cores.

``write()`` waits until the driver has finished accessing the frame. Use ``write_async()`` when the application can perform useful work during LCD transfer. Rendering and copying into native storage finish before ``write_async()`` returns; the source image can then be reused or released.

.. code-block:: python

   lcd = display.Display(worker_core=0)
   ticket = lcd.write_async(sensor.snapshot(), fit=True)
   try:
       while True:
           frame = sensor.snapshot()
           # Process the next frame while the previous frame is being displayed.
           frame.draw_cross(frame.width() // 2, frame.height() // 2)
           lcd.wait(ticket)
           ticket = lcd.write_async(frame, fit=True)
   finally:
       lcd.deinit()

The integer ticket identifies one submission. At most one ticket may be outstanding: a second ``write_async()`` raises ``OSError(EBUSY)`` until the first is acknowledged by ``wait()`` or ``flush()``. Frames are not silently discarded. A successfully acknowledged ticket cannot be reused.

``wait(ticket, timeout_ms=None)`` waits for that submission and acknowledges it. ``flush(timeout_ms=None)`` waits for the current submission; it succeeds immediately if none exists. A finite timeout raises ``OSError(ETIMEDOUT)`` without freeing the frame or consuming its ticket. Wait again or flush to complete cleanup. Driver errors raise ``OSError``; storage that may still be read by DMA remains reserved until the driver confirms completion.

``write()``, ``clear()`` and ``deinit()`` complete outstanding work before changing display resources. Screen capture waits for a pending transfer without consuming the ticket. After capture, call ``wait()`` or ``flush()`` as usual to acknowledge the submission and receive any driver error. ``deinit()`` uses a one-second cleanup budget. If it times out, native resources remain owned by the service and cleanup can be retried. Explicitly call ``deinit()`` for deterministic cleanup; garbage collection is not a substitute for waiting on an active transfer.

Call ``set_worker_core(core)`` only after ``flush()``. It changes the LCD worker's core, leaving the VM and inference tasks in place. Invalid or unavailable cores are rejected. Rebinding creates the replacement worker before releasing the original, so it temporarily needs memory for both workers. If allocation fails, ``OSError(ENOMEM)`` leaves the original worker and its core unchanged; normal writes remain available. Select the core at construction when memory is tight. Measure the complete application workload before selecting a core: panel bandwidth and CPU contention can limit the benefit of overlap.

``media_info()`` reports the configured and observed worker core, stack size and unused stack high-water mark, frame-pool storage and active job/lease counts. These values describe the display service; they are not a device-wide memory or CPU-utilization measurement.

Measuring Pipeline Performance
------------------------------

Measure ``write_async()`` and ``wait()`` separately. The first includes rendering and submission; the second includes only the remaining wait and acknowledgement. A short ``wait()`` after inference indicates that much of the transfer has already completed, not that the LCD transfer itself became faster. Similarly, the duration of ``Model.predict()`` includes image preprocessing and Python result conversion as well as model execution.

For a camera/inference pipeline, process the next input while the previous native display frame is in flight, then acknowledge its ticket before submitting the next output. Include the final outstanding transfer when measuring total batch time. Use identical static inputs to verify numerical equivalence; live camera runs may see different inputs and detection counts. The reusable ``tools/tests/display_media/python_media_segments.py`` workload supports both cases, selected by ``VISION_SEGMENT_CASE``, with explicit ``VISION_TEST_MODEL_DIR`` and ``VISION_TEST_WORKER_CORE`` settings.

Backlight and Cleanup
---------------------

.. code-block:: python

   lcd = display.Display(backlight=80)
   print("panel:", lcd.width(), "x", lcd.height())
   lcd.backlight(30)
   lcd.clear()
   lcd.deinit()

Backlight values are percentages from 0 to 100. Call ``deinit()`` when an application permanently releases the display; do not write frames after the driver has been deinitialized.

.. seealso::

   Runnable example: ``example/06-Peripherals/01-Display/lcd_preview.py``.

.. include:: _generated/display.rst
