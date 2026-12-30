image -- Image Processing
=========================

:link_to_translation:`zh_CN:[中文]`

The ``image`` module provides the :py:class:`Image` object and the vision algorithms built on OpenMV ``imlib``: drawing, format conversion, filtering, color/blob analysis, and feature detection (lines, line segments, circles, rectangles, QR codes, and AprilTags). The codec stream type :py:class:`imageio.ImageIO` is documented in :doc:`imageio`.

.. only:: esp32p4

   :py:meth:`image.Image.find_barcodes` requires the ZXing-C++ backend. The standard P4X-EYE and P4X-Function-EV-Board firmware enable it. Check the :doc:`board support table <../target-support/index>` for board capabilities.

Drawing and Color-Blob Tracking
-------------------------------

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

An RGB565 threshold contains six LAB limits: ``(L_min, L_max, A_min, A_max, B_min, B_max)``. ``pixels_threshold`` rejects regions containing too few matching pixels, while ``area_threshold`` rejects regions whose bounding box is too small. Blob coordinates are returned in source-image pixels and can be passed directly to drawing methods.

When you supply ``threshold_cb`` or ``merge_cb``, ``find_blobs()`` allocates one temporary copy of the entire source image, even if you specify a smaller ROI. Treat the source image and its backing buffer as read-only inside either callback. Draw on the image after ``find_blobs()`` returns, as in the example above.

Some operations, including ``set_pixel()`` on the source, raise ``RuntimeError`` immediately. If the callback changes the source through another method or a buffer alias, ``find_blobs()`` restores the image when it detects the change and raises ``RuntimeError``. If the callback raised its own exception, that exception takes precedence. If an external buffer moved or became too short, the image keeps the saved copy instead of resizing the external buffer.

Filtering and Binary Segmentation
---------------------------------

.. code-block:: python

   sensor.set_pixformat(sensor.GRAYSCALE)
   img = sensor.snapshot()
   img.gaussian(1)
   img.binary([(80, 255)])
   img.erode(1)
   img.dilate(1)
   img.flush()

``gaussian()`` suppresses high-frequency noise before thresholding. ``binary()`` converts matching grayscale values to the active binary value, and the erosion/dilation pair removes isolated pixels and restores the main regions. These methods modify the image in place.

QR Code Recognition
-------------------

.. code-block:: python

   sensor.set_pixformat(sensor.GRAYSCALE)
   img = sensor.snapshot()
   for code in img.find_qrcodes():
       img.draw_rectangle(code.rect(), color=255, thickness=2)
       print(code.payload())

``find_qrcodes()`` returns geometry and decoded payload data. Grayscale input generally reduces processing cost, and a smaller ROI can be supplied when the code is expected in a known part of the frame.

Line, Segment, and Circle Detection
-----------------------------------

.. code-block:: python

   img = sensor.snapshot()
   for line in img.find_lines(threshold=1400, theta_margin=25, rho_margin=25):
       img.draw_line(line.line(), color=255, thickness=2)

   for segment in img.find_line_segments(threshold=50, merge_distance=10):
       img.draw_line(segment.line(), color=255, thickness=2)

   for circle in img.find_circles(threshold=2500, r_min=8, r_max=80, r_step=4):
       img.draw_circle(circle.x(), circle.y(), circle.r(), color=255, thickness=2)

``find_lines()`` and ``find_circles()`` use Hough accumulator thresholds. ``find_line_segments()`` uses the Edge Drawing Lines detector, where ``threshold`` is the minimum Sobel gradient magnitude and ``merge_distance`` joins nearby segments. Increasing thresholds reduces weak detections; constraining the radius range, ROI, or image resolution lowers computation and usually improves stability.

``find_rects()`` retains the original corners when an edge lacks enough gradient samples for refinement. When two detections overlap, it prefers a fully refined fit.

Reuse a Destination Image
-------------------------

Allocate a destination once for repeated GRAYSCALE or RGB565 transforms. The ``out`` keyword on ``to_grayscale()``, ``to_rgb565()``, ``copy()``, ``crop()``, and ``scale()`` writes directly to that image and returns it. When supplied, ``out`` takes precedence over ``copy``.

.. code-block:: python

   import image

   gray = image.Image(rgb.width(), rgb.height(), image.GRAYSCALE)
   rgb.to_grayscale(out=gray)

The source and destination must have separate pixel spans. The destination must be writable and match the result's dimensions and format. This path supports nearest-neighbor cropping, scaling, and conversion between packed GRAYSCALE and RGB565 with default channel, alpha, and palettes. The same destination receives updated pixels on every call. To supply your own bytes, construct the destination with ``Image(width, height, pixel_format, buffer=pixels)`` and keep the backing buffer at a fixed size while the image uses it.

For ``image.YUV422`` input, ``to_grayscale(out=gray)`` and ``to_rgb565(out=rgb)`` accept an unscaled nearest-neighbor ROI with default channel and alpha, no palettes and no rotation or reflection. Use a separate destination image of the ROI size.

For baseline JPEG input, ``to_grayscale(out=gray)`` and ``to_rgb565(out=rgb)`` decode the full image into a separate destination of the same dimensions. Use the default transform settings without cropping, scaling, palettes, rotation or reflection.

Packed YUYV stores Y0, Cb, Y1, Cr. YVYU stores Y0, Cr, Y1, Cb. Older builds interpreted the two chroma channels in reverse. Remove any manual Cb/Cr swap made to compensate, or rebuild with ``CONFIG_ESP_VISION_LIBS_LEGACY_YUV422_CHROMA=y`` to keep the old colors. The option applies to packed image reads, RGB conversion, rendering and JPEG encoding. Raw copies, crop phase, grayscale and single-color conversion are unchanged.

On ESP32-P4, an unscaled nearest-neighbor copy into a separate image of the same packed format also accepts combinations of ``HMIRROR``, ``VFLIP`` and ``TRANSPOSE``. For example, ``img.copy(hint=image.TRANSPOSE, out=dst)`` requires a destination with width and height exchanged. PPA SRM is optional. The software implementation handles unavailable hardware and incompatible alignment.

For unscaled GRAYSCALE or BINARY input, ``to_rgb565(color_palette=palette, out=destination)`` writes directly into the supplied RGB565 image. Pass a 256-pixel RGB565 palette image and use the default channel and alpha. The destination dimensions must match the selected ROI.

For an unscaled Bayer crop whose left and right edges lie strictly inside the source image, ``to_rgb565(roi=roi, out=destination)`` writes directly into a 16-bit-aligned RGB565 destination. Use nearest-neighbor interpolation, default channel and alpha, and no palettes, mirroring, or transpose.

A plain full-frame GRAYSCALE/RGB565 conversion with ``copy=True`` owns a separate pixel buffer. Its ``bytearray()`` and memory views keep these pixels alive after the image is released. Equal-length writes update the shared pixels. Resizing that bytearray detaches it from the image.

Encode and Save an Image
------------------------

.. code-block:: python

   import image

   img = sensor.snapshot()
   jpg = img.to_jpeg(quality=85, subsampling=image.JPEG_SUBSAMPLING_420)
   jpg.save("/sdcard/snapshot.jpg")
   print("encoded bytes:", jpg.size())

To reuse JPEG storage across frames, allocate a bytearray once outside the capture loop. Pass it or a writable byte memoryview to ``to_jpeg()`` or its alias ``compress()`` on a full GRAYSCALE or RGB565 frame. The method returns the encoded length, preserves the source and leaves the unused tail untouched. The output must be nonempty and separate from the source. A short buffer raises ``ValueError`` without changing its contents. Size the buffer for your workload and handle overflow. Consume the result before reusing the buffer. Omitting ``out`` retains the existing in-place and ``copy=True`` behavior.

.. code-block:: python

   storage = bytearray(128 * 1024)
   for _ in range(10):
       frame = sensor.snapshot()
       n = frame.to_jpeg(quality=40, out=storage)
       print(n)

The main VM task stages the encoded bytes separately from preview. It can retain up to 1 MiB of DMA output and 128 KiB of software scratch until encoder deinitialization. Larger workspaces are released after the call.

JPEG quality trades encoded size for detail, and 4:2:0 chroma subsampling usually produces the smallest color image. Saving requires the destination filesystem to be mounted and writable.

``Image(path)`` can load baseline and progressive JPEGs as compressed images. Loading preserves the encoded bytes. Operations that need decoded pixels require a JPEG mode supported by the firmware decoder. ``Image.save(path)`` accepts binary, grayscale, RGB565, Bayer and YUV422 images when saving to JPEG.

When saving to JPEG, ``roi=(x, y, w, h)`` selects the region to encode. A full-image JPEG save copies the original bytes. Cropping an existing JPEG requires decoding and re-encoding it at the requested quality. If decoding fails, the destination file is left untouched.

ESP32-S3 uses software decoding. ESP32-P4 and ESP32-S31 prefer hardware decoding for compatible baseline JPEGs, including grayscale to grayscale and common color inputs to RGB565. Incompatible inputs, color-to-grayscale conversion and driver failures use software. Pixel values can differ between decoders. Disable ``CONFIG_ESP_VISION_LIBS_HW_JPEG_DECODER`` at build time for reproducible software output.

JPEG grayscale conversion and palette lookup use the decoded JPEG luma. Supplying ``rgb_channel`` selects a channel from the decoded color image.

Most in-place methods return the image itself, so operations can be chained: ``img.to_grayscale().gaussian(1).binary([(128, 255)])``.

.. seealso::

   For the theory behind these methods, see :doc:`../concepts/image-model` (pixel formats, color spaces, the frame buffer) and :doc:`../concepts/image-processing` (filtering, thresholding, feature detection).

   Runnable examples: ``example/02-Image-Processing`` (drawing, filters, color tracking, frame differencing), ``example/04-Barcodes`` (QR codes), and ``example/05-Feature-Detection`` (AprilTags, lines, line segments, circles).

.. include:: _generated/image.rst
