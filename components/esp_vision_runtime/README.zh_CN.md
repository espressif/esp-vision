# ESP-VISION Runtime

[English](README.md) · [多模型示例](examples/all_in_one/README.zh_CN.md) · [API 参考](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/native-framework/runtime/reference.html)

`esp_vision_runtime` 为使用 `esp_vision_libs` 的原生 ESP-IDF 应用提供可选的异步推理调度功能。例如，相机可以继续采集图像，FreeRTOS 工作任务同时运行目标检测，再把选中的目标区域交给第二个模型处理。设计目标是让应用决定哪些帧必须处理、预留多少内存、何时复用缓冲区，避免为每个模型重复编写调度逻辑。

## 何时为 Libs 应用加入 Runtime

[ESP Vision Libs](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/native-framework/libs/index.html) 提供同步的图像处理、推理和跟踪算法。每个 Runtime 实例使用一个工作任务调用这些接口。已有调度逻辑的原生应用可以直接调用 Libs。例如，ESP-VISION 的 MicroPython 固件通过 Python 绑定直接调用 Libs，方便开发者交互式验证原型。

| 应用需求 | Runtime 接口与行为 |
| --- | --- |
| 逐个检查已接收的样本 | `esp_vision_runtime_submit()` 将任务放入队列，通过请求 ID 和应用传入的标记关联结果。队列或结果槽已满时，应用需处理提交失败。 |
| 实时预览优先显示最新结果 | `esp_vision_runtime_offer()` 只保留一帧待处理图像。新帧替换等待中的旧帧并归还旧帧缓冲区，已开始的模型调用会执行完毕。 |
| 检测后再分类或跟踪 | 用执行计划串联多个阶段，从前序检测结果中选择目标区域，并限制目标数和模型调用次数。 |
| 切换模型或输入源 | 停止当前计划、选择新计划并重新启动。新的轮次标识（epoch）用于拒绝旧输入源的帧。结果由应用任务分发。 |

## 安装与配置

Runtime 版本发布后，在 `main/idf_component.yml` 中声明依赖。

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

## 性能与内存预算

### 逐帧同步 C 调用与最新帧调度对比

在主机上测试 C 调度核心时，连续提供四张可区分的 4×4 GRAY8 图像，等四帧全部到达后再让工作任务运行。三条路径使用同一个单阶段 C 测试回调，任务队列和结果池各配置 4 个槽位。

| 输入策略 | 模型调用次数 | 实际处理的帧序号 | 归还输入数 |
| --- | ---: | --- | ---: |
| 逐帧同步 C 调用 | 4 | 1、2、3、4 | 4 |
| Runtime `submit` | 4 | 1、2、3、4 | 4 |
| Runtime `offer` | 1 | 4 | 4 |

在这次突发输入中，最新帧策略跳过了 3 帧过期输入，**模型调用次数减少 75%**。只有允许丢弃中间结果时才适合这样做。工作任务能跟上采集速度时，四帧可能都会执行。该测试统计调用次数和缓冲区归还情况，未测量推理耗时或设备帧率。单个算子使用的 Libs 后端与直接 C 调用相同。

### 单个实例的资源预算

| 资源 | 上限或分配量 |
| --- | --- |
| FreeRTOS 工作任务 | 一个任务，在内部 RAM 中分配 8 KiB 栈 |
| 模型与执行计划 | 最多注册 16 个模型，每个计划最多 8 个阶段，每次输入最多调用模型 64 次 |
| 任务队列与结果槽 | `1 ≤ queue_depth ≤ completion_count ≤ 64`，另可保留一帧等待处理的最新图像 |
| 结果数据与模型状态 | 创建时预留 `completion_count × result_bytes + 2 × state_bytes` 字节，另需调用记录与队列管理空间 |

[多模型示例](examples/all_in_one/README.zh_CN.md) 为结果预留 4 块 128 KiB 缓冲区，为状态预留 2 块 16 KiB 缓冲区，合计 **544 KiB**。工作任务栈、管理数据、模型工作区和输入图像另计。实际应用应按执行计划所需的最大结果和状态配置容量。评估实时视频时，建议同时统计采集到结果的延迟、被替换的帧数和吞吐量。
