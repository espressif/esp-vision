Native Runtime
======================================================================

:link_to_translation:`zh_CN:[中文]`

Declare Runtime in the application manifest and enable the Libs backends needed by the selected models in menuconfig.

.. code-block:: yaml

   dependencies:
     espressif/esp_vision_runtime: "^0.1.0"

For unpublished candidates, override the Runtime and its private Libs dependency with matching local packages. Follow the :download:`all-in-one example guide <../../../../components/esp_vision_runtime/examples/all_in_one/README.md>` for asset selection, build options and expected output.

Optional asynchronous consumer of Libs
----------------------------------------------------------------------

The native ``esp_vision_runtime`` component uses the synchronous public Libs C ABI. Python and direct native Libs applications remain independent. Frame ownership, queues, worker execution, source draining and result delivery belong to Runtime/application/platform; camera, ISP, LCD and DMA drivers remain in the platform.

The scheduler in ``vision_runtime.c`` retains one active plan, bounded submit FIFO and latest input, request/result slots, model use counts and separate one-shot/continuous state. ``vision_runtime_freertos.c`` supplies one worker and synchronous management commands; submit/offer admission runs in the caller task. ``vision_models.cpp`` owns built-in model assets and maps business profiles to current Libs model/task calls without copying algorithms.

Public states are IDLE, RUNNING and CLOSED. Switch by stopping, selecting/configuring, and starting a new epoch. Cooperative cancellation never interrupts a synchronous backend call. Stop waits for Runtime/source obligations without waiting for application dispatch; a cleanup failure retains resources and can be retried. Destroy requires all result callbacks and concurrent API users to finish.

Successful admission borrows input until release; rejection does not borrow. Release ends only Runtime's borrow. A shared owner waits for all consumers, including independent LCD/DMA access, before reusing physical storage. Application dispatch borrows self-contained results until callback return. Executed offered inputs also produce completions; displaced unexecuted inputs only release their borrow.

Select Libs backends explicitly; optional Runtime does not enable every algorithm. The component's bilingual README and three public headers define configuration, typed result layouts, cleanup failures and callback restrictions. The existing native ``all_in_one`` example uses real model adapters and read-only ROM VFS. See :doc:`validation` for validation scope.

Built-in image adapters borrow read-only frame and ROI views without copying pixels. Input storage and stride must remain valid until release; this view does not grant write access. OCR text results retain complete UTF-8 characters when a result slot is too small, and report truncation. Result slots remain owned by Runtime until dispatch returns.

Application call sequence
-------------------------

#. Create the instance with ``esp_vision_runtime_create()`` and set explicit queue, result-slot and workspace capacities.
#. In IDLE, register and load models. Start the plan and retain the returned epoch for offers from that source.
#. Submit individual jobs or offer the latest frame. Keep borrowed storage alive until its release callback finishes. When admission fails, the caller retains the input.
#. Call ``esp_vision_runtime_dispatch()`` on the application task. Copy any result needed beyond the callback. Stop the plan before switching models.
#. Close the idle instance, dispatch retained completions, then destroy it after all concurrent API users have finished.

The :download:`lifecycle API <../../../../components/esp_vision_runtime/include/esp_vision_runtime.h>`, :download:`input and result types <../../../../components/esp_vision_runtime/include/esp_vision_runtime_types.h>` and :download:`built-in model configuration <../../../../components/esp_vision_runtime/include/vision_models.h>` are shipped with the component.

.. toctree::
   :maxdepth: 2

   reference
   validation
