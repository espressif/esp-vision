原生 Runtime
======================================================================

:link_to_translation:`en:[English]`

在应用清单中声明 Runtime，并通过 menuconfig 启用所选模型需要的 Libs 后端。

.. code-block:: yaml

   dependencies:
     espressif/esp_vision_runtime: "^0.1.0"

对于未发布的候选，在应用中用匹配的本地组件覆盖 Runtime 及其私有依赖 Libs。模型资产、选项和运行输出见 :download:`原生示例指南 <../../../../components/esp_vision_runtime/examples/all_in_one/README.zh_CN.md>`。

Libs 的可选异步消费者
----------------------------------------------------------------------

原生 ``esp_vision_runtime`` 组件调用 Libs 公共同步 C ABI。Python 和直接原生 Libs 应用保持独立。帧所有权、队列、worker 执行、source 排空和结果交付属于 Runtime/应用/平台，相机、ISP、LCD 与 DMA 驱动留平台。

``vision_runtime.c`` 保留一个活动计划、有界 submit FIFO 和 latest、请求/结果槽、模型使用计数及独立 one-shot/连续状态。``vision_runtime_freertos.c`` 提供单 worker 和同步管理命令，submit/offer 在调用任务准入。``vision_models.cpp`` 持有内置模型资产，将业务配置映射到当前 Libs model/task 调用，不复制算法。

公开状态为 IDLE、RUNNING、CLOSED。切换须先停止，选择/配置后再启动新 epoch。合作取消不强制中断同步后端调用。stop 等 Runtime/source 责任，不等应用 dispatch；清理失败保留资源并可重试。destroy 要求结果回调结束且没有并发 API 用户。

成功准入才借用输入到 release，拒绝不借用。release 仅结束 Runtime 本份借用；共享 owner 等所有消费者（含独立 LCD/DMA）结束访问后才物理复用。应用 dispatch 借用自包含结果到 callback 返回。已执行的 offer 也产生 completion，未执行而被替换的输入只结束借用。

显式选择 Libs 后端，可选 Runtime 不会启用全部算法。组件双语 README 和三个公开头定义配置、类型化结果布局、清理失败及回调限制。现有原生 ``all_in_one`` 使用真实模型适配器与只读 ROM VFS。验证范围见 :doc:`validation`。

内置图像适配器以只读视图借用帧及 ROI，不复制像素。输入存储及步长须在 release 前保持有效；该视图不授予写权限。OCR 结果槽空间不足时只保留完整的 UTF-8 字符并标记截断。结果槽由 Runtime 持有，直到 dispatch 回调返回。

应用调用顺序
------------

#. 调用 ``esp_vision_runtime_create()`` 创建实例，指定队列深度、结果槽和工作区容量。
#. 在 IDLE 中注册并加载模型，启动计划，保存返回的 epoch，用于标识来源的连续输入。
#. 通过 submit 提交单次任务，或通过 offer 提供最新帧。准入成功后，借用的存储须保持有效直至归还回调结束；准入失败时输入仍归调用者。
#. 在应用任务中调用 ``esp_vision_runtime_dispatch()``。需要在回调返回后继续使用结果时，在回调中复制。切换模型前先停止计划。
#. 在 IDLE 中关闭实例，分发剩余结果，等待并发 API 使用者结束后销毁实例。

随包提供 :download:`生命周期 API <../../../../components/esp_vision_runtime/include/esp_vision_runtime.h>`、:download:`输入与结果类型 <../../../../components/esp_vision_runtime/include/esp_vision_runtime_types.h>` 和 :download:`内置模型配置 <../../../../components/esp_vision_runtime/include/vision_models.h>`。

.. toctree::
   :maxdepth: 2

   reference
   validation
