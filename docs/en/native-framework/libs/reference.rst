Native Libs C/C++ reference
===========================

:link_to_translation:`zh_CN:[中文]`

This reference is generated from the public C headers. See :doc:`usage` for layouts, ownership and output handling. ``esp_vision_libs.h`` includes the always-available core and the operation families enabled by the build. Include a dedicated header to use its value types independently of that selection. Check the corresponding ``ESP_VISION_LIBS_HAS_*`` macros and query ``esp_vision_libs_get_capabilities()`` before calling optional operations.

Availability by header
----------------------

Names in the gate column omit the ``ESP_VISION_LIBS_`` prefix. Optional headers live under ``esp_vision_libs/``. PNG decoding also requires ``HAS_PNG_DECODE``.

.. list-table::
   :header-rows: 1
   :widths: 45 23 32

   * - Header
     - Declaration gate
     - Purpose
   * - ``esp_vision_libs_types.h``
     - Always
     - Shared values, image descriptors and borrowed view conversion
   * - ``esp_vision_libs_context.h``
     - Always
     - Context, capabilities and budgets; includes shared types
   * - ``image/types.h``
     - Types always
     - Image configurations and value types
   * - ``image/transform.h``
     - ``HAS_IMAGE``
     - Pixel access, color conversion, crop, resize and transforms
   * - ``image/filter.h``
     - ``HAS_IMAGE``
     - Filters, thresholding and morphology
   * - ``image/math.h``
     - ``HAS_IMAGE``
     - Arithmetic and logical operations
   * - ``image/draw.h``
     - ``HAS_IMAGE``
     - Drawing and canvas masks
   * - ``image/statistics.h``
     - ``HAS_IMAGE``
     - Histograms, statistics and regression
   * - ``image/codec.h``
     - ``HAS_CODEC``
     - Probe, decode, encode and JPEG helpers
   * - ``model/tensor.h``
     - Types always
     - Dtypes, quantization and tensor metadata
   * - ``model/model.h``
     - ``HAS_INFERENCE``; profiling: ``HAS_ESPDL``
     - Model lifecycle, modes and raw/image inference
   * - ``task/results.h``
     - Types always
     - Inference records and caller buffers
   * - ``task/blob.h``
     - ``HAS_FEATURES``
     - Blobs, callbacks and histograms
   * - ``task/geometry.h``
     - ``HAS_FEATURES``
     - Lines, segments, circles and rectangles
   * - ``task/tag.h``
     - ``HAS_FEATURES``
     - AprilTags and optional pose
   * - ``task/template.h``
     - ``HAS_FEATURES``
     - GRAY8 template matching and eye location
   * - ``task/barcode.h``
     - QR: ``HAS_FEATURES``; 1D: ``HAS_BARCODE``
     - QR bytes and Code 128/EAN/UPC UTF-8 HRI
   * - ``task/classification.h``
     - ``HAS_INFERENCE``
     - IMAGENET classification
   * - ``task/detection.h``
     - ``HAS_ESPDL``
     - ESPDET, pedestrian and YOLO11
   * - ``task/pose.h``
     - ``HAS_ESPDL``
     - COCO17 poses and keypoints
   * - ``task/ocr.h``
     - ``HAS_ESPDL``
     - DB regions, CTC text and raw tensors
   * - ``task/tracking.h``
     - ``HAS_TRACKING && HAS_ESPDL``
     - Stateful NanoTrack

Shared types and context
------------------------

``esp_vision_libs_types.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: esp_vision_libs_types.h
   :project: esp_vision_libs

``esp_vision_libs_context.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: esp_vision_libs_context.h
   :project: esp_vision_libs

Image operations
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

Models and tensors
------------------

``esp_vision_libs/model/tensor.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: model/tensor.h
   :project: esp_vision_libs

``esp_vision_libs/model/model.h``
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. doxygenfile:: model/model.h
   :project: esp_vision_libs

Vision tasks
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
