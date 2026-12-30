espdl -- Model Inference
========================

:link_to_translation:`zh_CN:[中文]`

The ``espdl`` module runs ESP-DL ``.espdl`` models on captured images. It provides task-specific wrappers for object detection (:py:class:`PedestrianDetect`, :py:class:`ESPDet`, :py:class:`YOLO11`), pose estimation (:py:class:`YOLO11nPose`), image classification (:py:class:`ImageNetCls`), and single-object tracking (:py:class:`NanoTrack`), plus :py:class:`Model` for exposing raw ESP-DL output tensors to Python.

The Python binding loads model assets and reserves its Libs model workspace in PSRAM. Insufficient PSRAM raises ``MemoryError``. ESP-DL can still use internal RAM for backend-managed resources.

Loaded ESP-DL, NanoTrack and TFLite models share a 16 MiB tensor arena budget within the Python VM. NanoTrack also checks the currently available budget when creating its temporary template arena. Model admission checks that at least 64 KiB of PSRAM remains and relies on the backend for its own allocation requirements. Releasing a model returns its arena capacity to the shared budget. The P4X-EYE DMA headroom check guards explicit image workspace reservations that fall back to internal RAM.

Execution mode
-------------------

Each model defaults to ``"single_core"``. For ``Model``, ``ESPDet``, ``PedestrianDetect``, ``YOLO11``, ``YOLO11nPose`` and ``ImageNetCls``, read the current setting with ``get_execution_mode()`` and change it with ``set_execution_mode(mode)``. Check ``espdl.supports_execution_mode("auto")`` first. Only dual-core ESP32-P4 and ESP32-S3 builds allow ESP-DL to select parallel kernels. Requesting ``"auto"`` on ESP32-S31 raises ``NotImplementedError``. A pose callback cannot read or change the active model’s mode until ``detect_while()`` returns.

Button-Confirmed Single-Object Tracking
---------------------------------------

``espdl.NanoTrack`` runs NanoTrack V2 full-INT8 models. Copy the three ``.espdl`` files from ``models/nanotrack_v2/`` to ``/sdcard/nanotrack_v2/``. Local quantization experiments live under ignored ``build/experiments/nanotrack-v2`` and are not included in a clean checkout. Use the ESP32-P4 exports for P4/S31; the mixed INT16 experiment exports are not accepted by this wrapper. S3 requires target-specific quantization and separate validation.

The native implementation is shared with the synchronous Libs API. Construction reads the search/head assets through MicroPython VFS and retains their immutable bytes until ``deinit()`` or finalization. The template path is retained as a Python object; each ``init()`` reads that asset through VFS, supplies its bytes to the synchronous Libs initializer, and releases the bytes on success or failure. The template file is required at ``init()``, not at construction. ``track()`` keeps only cached target features and the search/head models.

``example/03-Machine-Learning/00-ESP-DL/nanotrack.py`` displays a centered 64x64 selection box. Place the target inside it and press BOOT (GPIO35 on ESP32-P4X-EYE and P4 Function EV Board) to start tracking; press again to return to selection. Missed matches keep the original template and continue local searching. The camera image is displayed at native size, center-cropped on smaller LCDs. Change ``BUTTON_PIN`` and ``BOX_SIZE`` for other hardware or target sizes. Inference precedes drawing so overlays do not enter model inputs.

The example uses a configurable ``MATCH_THRESHOLD = 0.95``. The displayed ``match`` value is a model score, not a target-identity probability.

.. literalinclude:: ../../../example/03-Machine-Learning/00-ESP-DL/nanotrack.py
   :language: python
   :start-at: from machine import Pin

``init(image, roi)`` caches target features, then frees the template model. Search and head models remain loaded; selecting a new target reloads the template model temporarily. Use unannotated RGB565 or grayscale images of the same dimensions throughout a track. The returned tuple is ``(x, y, w, h, score)``; below-threshold results return ``None`` without updating the previous search state. Scores do not guarantee target visibility. This is local single-object tracking without automatic global reacquisition or training of network weights.

Raw Output Tensors
------------------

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

Use :py:class:`Model` when the built-in task wrappers do not match a model's output layout. ESP-DL still performs image preprocessing and inference; ``predict()`` returns the raw output tensors so Python code can run the model-specific decode. ``inputs()`` and ``outputs()`` return ``TensorInfo`` tuples ``(name, shape, dtype, exponent)``. ``predict()`` returns ``RawTensor`` tuples ``(name, shape, dtype, exponent, bytes)`` keyed by output tensor name. Decode the raw bytes according to ``dtype``, apply the ESP-DL power-of-two ``exponent`` scale, and run logic such as sigmoid, box decode, NMS, softmax, or top-k selection. When ``letterbox=True``, remove the model-input padding before mapping coordinates back to the source image.

For PP-OCRv6 recognition, ``model.recognize_ctc(line, charset)`` runs inference and greedy CTC decoding in Libs. Pass an RGB565 text line already oriented, resized and padded to the model dimensions. Use the same normalization and channel order as for ``predict()``. The model must have a single signed INT8 output with power-of-two quantization and the class count in its last dimension. Each class occupies a four-byte record in ``charset``. Record zero is blank. Each subsequent record contains one UTF-8 character padded with zero bytes.

The result is ``(text, mean_confidence)``, or ``("", 0.0)`` when no character is emitted. The native path avoids copying logits into Python. Use ``predict()`` for raw tensors or a custom decoder. On earlier firmware check ``hasattr(model, "recognize_ctc")`` before calling the method.

Object Detection
----------------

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

``score`` removes low-confidence candidates, while ``nms`` controls suppression of overlapping boxes. Detection coordinates are mapped back to the input image and can be used directly for drawing. Load a model once and reuse it across frames; ``deinit()`` releases model weights and intermediate buffers.

PicoDet
-------

PicoDet is the detector family used by the bundled pedestrian model. Its anchor-point output tensors are decoded by ESP-DL's Pico postprocessor; this output layout is distinct from ESPDet and YOLO11.

PedestrianDetect
----------------

:py:class:`PedestrianDetect` is the Python API for the bundled 224x224 PicoDet pedestrian model. It uses the model's preprocessing defaults and returns the standard detection tuples:

.. code-block:: python

   det = espdl.PedestrianDetect(
       "/sdcard/pedestrian_detect/pedestrian_detect_pico.espdl",
       score=0.7,
       nms=0.5,
   )

Image Classification
--------------------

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

Classification returns up to ``topk`` ``(label, score)`` pairs in descending score order, including only scores strictly greater than the configured threshold. Convert file images to RGB565 when necessary so the input format is accepted by the wrapper.

Pose Estimation
---------------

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

Each pose result contains 17 COCO keypoints. A point with confidence below 0.5 is returned as ``(0, 0)`` and should be skipped before drawing or computing joint geometry.

On dual-core ESP32-P4 builds with external task stacks enabled, ``pose.detect_while(img, service)`` returns the same results as ``detect(img)``. It copies the input before starting native inference on the other core. The VM calls ``service()`` with no arguments while it waits. Keep the callback short. Its return value is ignored and the number of calls is not guaranteed. The callback may reuse the original image buffer. A 320×240 RGB565 snapshot takes 153,600 bytes plus result storage. The model reuses this PSRAM until ``deinit()``. The shared worker retains its 16 KiB stack for later calls.

Call from the main VM task. Only one serviced detection can run at a time. Calling ``detect()``, ``set_thresholds()`` or ``deinit()`` on the active detector raises ``RuntimeError``. A callback exception or interrupt propagates after the native job finishes. If snapshot allocation fails, ``MemoryError`` is raised before any callback. Use ``hasattr(pose, "detect_while")`` to check availability and call ``pose.detect(img)`` on other targets.

Adjust Thresholds at Runtime
----------------------------

.. code-block:: python

   det.set_thresholds(score=0.65, nms=0.6)

Thresholds can be changed without reloading the model, which is useful when adapting an application to lighting, distance, or scene-density changes.

Result tuples
-------------

- TensorInfo: ``(name, shape, dtype, exponent)``
- RawTensor: ``(name, shape, dtype, exponent, bytes)``
- Detection: ``(x, y, w, h, score, category)``
- Pose: ``(x, y, w, h, score, category, keypoints)`` with 17 COCO keypoints
- Classification: ``(label, score)``
- Tracking: ``(x, y, w, h, score)`` or ``None`` below the match threshold

.. seealso::

   :doc:`../concepts/ai-inference` describes the ESP-DL inference pipeline, the ``.espdl`` format, quantization, and pre-/post-processing. To deploy a new model, see :doc:`../how-to/add-model`.

   Runnable examples: ``example/03-Machine-Learning/00-ESP-DL`` (pedestrian detection, ESP-DL raw output decoding, ESPDet, YOLO11, pose, ImageNet classification, BOOT-confirmed NanoTrack tracking).

.. include:: _generated/espdl.rst
