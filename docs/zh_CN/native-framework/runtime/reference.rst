原生 Runtime C/C++ API 参考
==============================================

:link_to_translation:`en:[English]`

公共头文件定义 Runtime 生命周期、模型适配器、输入借用和结果交付。应用调用顺序见 :doc:`index`，内置适配器使用的同步算法见 :doc:`../libs/reference`。

生命周期与执行
--------------

.. doxygenfile:: esp_vision_runtime.h
   :project: esp_vision_runtime

输入、输出与回调类型
--------------------

.. doxygenfile:: esp_vision_runtime_types.h
   :project: esp_vision_runtime

内置模型适配器
--------------

.. doxygenfile:: vision_models.h
   :project: esp_vision_runtime
