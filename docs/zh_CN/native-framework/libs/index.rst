ESP Vision Libs
===============

:link_to_translation:`en:[English]`

在 ESP-IDF 的 C 或 C++ 应用中调用同步视觉算法。调用者提供输入和输出存储，context 管理工作区及跨调用使用的库资源。

在应用清单（``main/idf_component.yml``）中声明组件依赖。

.. code-block:: yaml

   dependencies:
     espressif/esp_vision_libs: "^0.1.0"

通过 menuconfig 启用应用所需的图像或模型后端。使用未发布的候选包时，在依赖项中设置 ``override_path`` 指向解包后的组件。

* :download:`图像、编解码与传统视觉基础 <../../../../components/esp_vision_libs/docs/image-algorithms.zh_CN.md>`
* :download:`模型与推理基础 <../../../../components/esp_vision_libs/docs/model-algorithms.zh_CN.md>`
* :download:`C 图像处理示例 <../../../../components/esp_vision_libs/examples/image_processing/README.zh_CN.md>`
* :download:`C++ 模型推理示例 <../../../../components/esp_vision_libs/examples/model_inference/README.zh_CN.md>`

.. toctree::
   :maxdepth: 2

   architecture
   usage
   image-backends
   reference
