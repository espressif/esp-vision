# ESP-VISION Runtime

[English](README.md)

`esp_vision_runtime` 是面向原生 C/C++ ESP-IDF 应用的可选异步模型/任务消费者。C 调度核心、FreeRTOS 桥及内置模型适配器每实例使用一个 worker，调用 `esp_vision_libs` 的公共同步 C API。Python 和直接 Libs 应用是独立消费者。

## 安装与配置

在 `main/idf_component.yml` 中声明 Runtime 依赖：

```yaml
dependencies:
  espressif/esp_vision_runtime: "^0.1.0"
```

未发布候选使用 `override_path` 指向解包后的 Runtime，并将其私有 `espressif/esp_vision_libs` 依赖覆盖到匹配的 Libs 候选。原生示例指南说明了本地候选组件的路径覆盖。所选 IDF 和后端版本须支持目标 ESP32-P4/S3/S31；manifest 要求 IDF 5.5 或更高版本。

应用配置显式选择所需 Libs 功能，Runtime 不会自动启用全部后端。ESP-DL 模型族需要 `CONFIG_ESP_VISION_LIBS_ESPDL=y`，TFLite 需要 `CONFIG_ESP_VISION_LIBS_TFLITE=y`，NanoTrack 另外需要 `CONFIG_ESP_VISION_LIBS_TRACKING=y`。关闭的内置模型族在读取资产前返回 `ESP_VISION_RUN_UNSUPPORTED`。自定义同步模型操作可在没有推理后端时使用调度核心。

## 运行与切换

`esp_vision_runtime.h` 提供生命周期、输入和结果 API，`esp_vision_runtime_types.h` 定义数据合同，`vision_models.h` 提供内置模型配置。公开头不暴露 Libs 或后端类型。应用提供已挂载 VFS、模型文件和输入缓冲。在 IDLE 注册/加载模型，启动一个活动计划，通过 submit 投递可靠任务或 offer 提供最新输入，在一个应用任务中 dispatch 结果。切换使用 `stop → 配置/选择 → start` 并取得新 epoch。公开状态为 IDLE、RUNNING、CLOSED，没有 pause/resume 或逐任务计划覆盖。

管理操作在 worker 上串行执行并同步返回；submit/offer 在调用任务中准入。取消在同步模型操作边界生效。stop 拒绝新输入，等待当前调用和 Runtime/source 责任，重置执行/跟踪状态后回到 IDLE。它保留已加载模型与未分发结果，不等待应用消费结果。close 从 IDLE 进入 CLOSED。destroy 前分发剩余结果，并由应用阻止并发 API 入场。

## 所有权与错误

成功准入才借用输入字节、tensor 描述符和 release context，拒绝不借用。release 在锁外恰好调用一次，可能早于 submit/offer 返回。未执行而被替换的 offer 只归还输入；已执行的 offer 发布 `origin=ESP_VISION_COMPLETION_OFFER` 的 completion，submit 使用 `ESP_VISION_COMPLETION_SUBMIT` 并携带 cookie。completion 的 `epoch` 标识绑定周期，`source_epoch` 标识依赖 source 的输入，独立存储为零。

带步长图像的 `bytes` 须覆盖 `(height - 1) * stride` 加末行像素，无需包含末行之后未使用的填充。RGB565 每像素占两字节，灰度占一字节。

release 结束 Runtime 本份借用，不代表 LCD/DMA 等其他消费者已结束借用。最终 owner 等所有读取者结束后决定物理复用。异步移交必须真实保活并由独立 owner 推进，source 仍承担的责任由 `source.stop/quiescent` 覆盖。未提供 quiescent 时，source.stop 须同步完成这些责任。NULL release 要求存储独立保活到 stop，例如静态数据。

dispatch 回调在应用任务锁外执行。结果归 Runtime 所有，借用到 callback 返回；长期保留须在 callback 内复制。发布记录及 tensor/text payload 自包含在结果槽中。核心检查存储身份、容量、kind、count 及嵌套范围；不合法输出标记失败并清空有效载荷。这些检查不能隔离任意自定义 C 代码的内存破坏。

自定义 load 可在失败时返回部分实例。带状态的 `unload(void **)` 仅在成功时清空实例，错误保留重试责任；带状态的 reset 在 arena 中保留清理失败的状态。状态清理失败后拒绝新输入，直到 stop 成功；stop 失败保留排空资源，下一次 stop 重试。`get_state` 报告最近完成的生命周期操作。失败加载若仍保留资源，须先 unload 再加载。destroy 失败保留 Runtime，可重试 destroy。清理失败后不能仅因 API 已返回就释放资产或 context。

## 模型与集成

内置模型族覆盖 ESPDet、pedestrian/PicoDet、YOLO11、COCO17 姿态、ImageNet 分类、原始 ESP-DL 图像推理、原始 TFLite tensor、OCR 检测/识别和 NanoTrack。Runtime 将业务配置映射到任务无关的 Libs 模型加载和逐调用任务配置，预处理与算法留在 Libs。原生 FILE 模板在跟踪初始化时经应用 C 文件系统和可选 IO hooks 读取；search/head 等 BORROW 资产保活到 Libs 句柄销毁。连续与 one-shot 跟踪状态独立，重启后须重新播种。

组件示例 [examples/all_in_one](examples/all_in_one/README.zh_CN.md) 使用真实内置适配器、合成输入、应用输入池和只读 ROM VFS，不依赖 SD。`tools/ci/build_vision_component_consumer.py --profile runtime` 将实际组件归档安装到独立 C11/C++17 应用；`--profile all-in-one` 使用这些归档构建现有 P4 模型例程。构建只证明集成，硬件执行及模型/精度覆盖必须有匹配证据。

## 组件文档

ESP-VISION 编程指南提供[组件指南](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/native-framework/runtime/index.html)和 [API 参考](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/native-framework/runtime/reference.html)。
