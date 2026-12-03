ESP Vision Libs
===============

:link_to_translation:`zh_CN:[中文]`

Use the synchronous C ABI from a C or C++ ESP-IDF application. The caller supplies input and output storage. A context holds the working memory and resources used across calls.

Add the component to the application manifest (``main/idf_component.yml``).

.. code-block:: yaml

   dependencies:
     espressif/esp_vision_libs: "^0.1.0"

Enable the image or model backends required by the application in menuconfig. For an unpublished candidate, point the dependency’s ``override_path`` at the unpacked component.

* :download:`Image processing, codecs, and classical vision <../../../../components/esp_vision_libs/docs/image-algorithms.md>`
* :download:`Models and inference <../../../../components/esp_vision_libs/docs/model-algorithms.md>`
* :download:`Image processing in C <../../../../components/esp_vision_libs/examples/image_processing/README.md>`
* :download:`Model inference in C++ <../../../../components/esp_vision_libs/examples/model_inference/README.md>`

.. toctree::
   :maxdepth: 2

   architecture
   usage
   image-backends
   reference
