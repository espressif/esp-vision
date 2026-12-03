Native Runtime C/C++ reference
==============================

:link_to_translation:`zh_CN:[中文]`

The public headers describe the Runtime lifecycle, model adapters, input borrowing and result delivery. See :doc:`index` for the application call sequence and :doc:`../libs/reference` for the synchronous algorithms used by the built-in adapters.

Lifecycle and execution
-----------------------

.. doxygenfile:: esp_vision_runtime.h
   :project: esp_vision_runtime

Input, output and callback types
--------------------------------

.. doxygenfile:: esp_vision_runtime_types.h
   :project: esp_vision_runtime

Built-in model adapters
-----------------------

.. doxygenfile:: vision_models.h
   :project: esp_vision_runtime
