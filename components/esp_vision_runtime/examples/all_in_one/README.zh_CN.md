# 原生 ESP-IDF all-in-one runtime 示例

[English](README.md)

选择两个类型化结果的图像模型后，还运行两阶段计划，将固定中央 ROI 送入第二个真实模型。固定 selector 在合成输入首阶段没有检测结果时也可执行；`ROI_PIPELINE_PASS` 证明裁剪推理及两个阶段完成，不代表检测精度。最终 `roi_pipeline` 字段记录该覆盖。

OCR 检测请求现有结果槽内可容纳的多项区域，避免例程主动限制 top-1 后又因自身截断检查失败。真实容量截断仍判为失败，阶段诊断包含返回的 count、bytes 和 capacity。

本 ESP32-P4 C/C++ 应用演示 `esp_vision_runtime` 组件如何运行 ESP-DL 和 TensorFlow Lite Micro 模型。图像输入为合成的 160×120 RGB565 帧，TFLite 使用符合模型 shape 和量化参数的零值 Tensor。示例验证执行和输入所有权，识别准确率及摄像头采集需另行验证。

默认嵌入 face、pedestrian、sine 和 person 模型，每轮每个模型提交三个 JOB，图像模型额外提供三个持续输入帧，共运行两轮。模型切换覆盖图像、Tensor 以及 ESP-DL 与 TFLite 组合。两个模型在 IDLE 加载，每次切换先等待当前 JOB 完成，停止当前计划，再启动下一个计划。`STALE_OFFER_PASS` 表示两种调用都返回 `NOT_READY`，一是向旧绑定提交帧，二是向当前绑定提交仍带旧 epoch 的来源帧。应用核对帧仍归自身持有，且 release 回调未执行。随后在新计划处理一帧。缺少模型对时，最终覆盖字段明确为 0。

应用提供只读 ROM VFS `/models`；适配器使用普通 IDF `fopen` 读取，再持有自己的对齐模型副本。不挂载、不格式化、不读取 FAT/SD。TFLite 输入元数据在加载前通过公开 FlatBuffer schema 解析，临时解析缓冲区随即释放。

## 编译与配置

使用 ESP-IDF 5.5.x 和带 PSRAM 的 ESP32-P4。默认板级设置面向 P4X-EYE：16 MiB flash、USB Serial/JTAG 应用 console、最低 chip revision 3.1。factory app 保持 `0x10000` 起始、7 MiB 大小，`ffat` 保持 `0x710000` 起始、`0x8F0000` 大小；应用不会打开该分区。其他硬件必须显式调整板级设置，不应扩大 app 分区覆盖已有数据。

在 ESP-VISION 检出的示例目录执行以下命令。构建会自动使用同一检出的 Runtime、Libs 和仓库模型目录。

```sh
export ESP_VISION_WORK_DIR=/your/writable/esp-vision-work
mkdir -p "$ESP_VISION_WORK_DIR/tmp"
export TMPDIR="$ESP_VISION_WORK_DIR/tmp" TMP="$ESP_VISION_WORK_DIR/tmp" TEMP="$ESP_VISION_WORK_DIR/tmp"
idf.py -B "$ESP_VISION_WORK_DIR/native-all-in-one" -DIDF_TARGET=esp32p4 build
```

外部构建通过 `ESP_VISION_MODELS_DIR` 指定模型资产目录。外部副本使用未发布组件时，在 `main/idf_component.yml` 中为 Runtime 声明版本和指向本地组件的 `override_path`，同时为匹配的 Libs 声明 `override_path` 和 `require: "no"`。应用提供只读 ROM VFS，并通过公开 FlatBuffer schema 读取输入规格。

在同一 build 目录运行 `menuconfig`，配置 **Native runtime all-in-one**。默认 case 字符串为 `face,pedestrian,sine,person`，严格资源检查启用。名字以逗号分隔，不带空格；空字符串发现全部 case。缺资源打印 `SKIP`；严格模式在 Runtime 创建前失败。非严格模式缺资源时最终为 `PARTIAL`。空/损坏/不可读文件、元数据失败、加载失败、执行失败及输出截断都必须 FAIL，不能伪装成缺资源跳过。

可选 case：`face`、`cat`、`cat_dog`、`dog`、`hand`、`hardhat`、`pedestrian`、`yolo`、`pose`、`raw`、`track`、`ocr_det`、`ocr_rec`、`sine`、`person`、`imagenet`。`raw` 与 YOLO 共用资源；`track` 使用 template/search/head，分别为 one-shot 与绑定提供 seed。ImageNet 由应用在资产目录的 `imagenet/imagenet_cls_mobilenetv2_s8_v1.espdl` 提供匹配 P4 的模型，启用 `NATIVE_EMBED_IMAGENET` 后嵌入，或自行通过其他 VFS 提供。

嵌入开关决定有哪些文件，case 字符串决定运行哪些模型，两者独立。较大模型组需要关闭不使用的默认资产。下表仅为模型字节，不含代码、rodata 和对齐：

| 嵌入组 | 字节数 |
| --- | ---: |
| 默认 face/pedestrian/sine/person | 1,234,176 |
| 额外 Pico | 2,644,176 |
| YOLO11 / raw | 2,861,408 |
| Pose | 3,128,144 |
| NanoTrack 三个 graph | 897,920 |
| OCR DET/REC/字典 | 1,944,056 |
| 全部组 | 12,709,880 |

全部资源无法放入 7 MiB app，应分组构建运行，例如启用 NanoTrack 后选择 `track,sine,person`，或启用 YOLO 并关闭不用的默认资源后分别选择 `yolo` 或 `raw`。超出 app 容量时由正常 IDF size check 拒绝，不能靠扩大分区覆盖已有数据。修改 `CONFIG_NATIVE_ASSET_DIR` 时，应用必须自行在 preflight 前挂载真实 VFS；当前示例只提供 `/models`。

在 ESP32-P4 上仅刷写应用时，应让应用配置的 L2 缓存容量及缓存行大小与设备现有 bootloader 一致。L2 的保留区域决定应用内部指令 RAM 的起始地址。bootloader 配置为 256 KiB L2 时，L2 地址空间内低于 `0x4ff40000` 的区域保留给缓存。刷写前使用 `esptool image_info` 检查应用入口及 IRAM 段地址。

## 生命周期与验收

四个预分配的 38,400-byte input block 循环复用。admission 失败时应用仍拥有输入；成功后仅 release callback 才能回收 block，tensor 描述符也保留在 block 中。dispatch 回调同步消费 completion 的借用数据，返回后不持有结果指针。注册复制模型配置；`stop()` 同步结束本轮运行并归还输入，之后才卸载和注销模型；`close()` 返回 CLOSED，分发剩余 JOB 结果后调用 `destroy()`、释放输入池并撤销 VFS。

回调检查状态、stage 数、截断、tensor 边界和最近重复终态 ID。日志输出真实结果 kind/count/bytes、部分 detection 与 float tensor 首值。关注 `CASE_PASS`、`MANUAL_PASS`、`SWITCH_PASS`、`RUNTIME_CLOSED accepted=… released=…` 及 `ALL_IN_ONE_DONE`。默认预期最终字段为 `status=PASS selected=4 skipped=0 image_switch=1 tensor_switch=1 backend_switch=1 roi_pipeline=1 hardware_camera=0`；仅编译成功不代表这些运行结果已经得到验证。

JOB 结果等待期限为 30 秒。启动、停止和关闭为同步操作。出错后应用依次停止、关闭、分发剩余结果并销毁 Runtime。停止等待正在执行的后端以及输入源清理，不暂停或强制中断推理。产品须定义后端或驱动永久阻塞时的恢复策略。

```mermaid
stateDiagram-v2
    [*] --> IDLE: create
    IDLE --> RUNNING: start
    RUNNING --> IDLE: stop
    IDLE --> CLOSED: close
    CLOSED --> [*]: dispatch results; destroy
```

```mermaid
flowchart LR
    APP["C++ app_main：有限case与切换"] -->|注册/加载/卸载| WORKER["FreeRTOS worker"]
    APP -->|submit/start/offer/stop| CORE["纯C runtime：计划、队列、epoch"]
    POOL["应用输入池：RGB565或tensor"] -->|成功接纳后借用| CORE
    WORKER -->|step：串行模型操作| CORE
    CORE --> MODEL["内置ESP-DL/TFLite适配器"]
    MODEL -->|fopen/read/close| VFS["只读ROM VFS /models"]
    MODEL --> LIBS["Libs public synchronous C ABI"]
    LIBS --> BACKEND["ESP-DL / TensorFlow Lite Micro"]
    CORE -->|最后一次读取后release| POOL
    APP -->|应用任务dispatch| RESULT["借用的completion结果"]
    CORE --> RESULT
```

`main.cpp` 负责有限业务流程与输入池，`tensor_metadata.cpp` 解析公开模型格式，`rom_vfs.c` 实现存储 provider。本示例没有假推理 adapter。真实硬件执行、准确率与延迟结论必须有对应板端日志；构建本身只证明编译链接。

硬件验证必须对应具体构建与选中 case：默认四模型及每个扩展组都需要各自的板端日志，不能因为代码列出了某家族、或者能嵌入文件，就宣称该家族已经通过实测。

默认应用 console 使用 USB Serial/JTAG。启用 `NATIVE_USB_OTG_CONSOLE` 后使用官方 `esp_tinyusb` USB-OTG CDC；该可选路径在运行前最多等待 DTR 60 秒，有限负载结束后保留 CDC。使用时重新打开枚举后的端口。不启用 USB MSC 或存储写入。

轮询使用 `vTaskDelay(1)`，至少让出一个 FreeRTOS tick；默认 100 Hz 下为 10 ms。这里只说明轮询节奏，不据此宣称 CPU 利用率。

示例预留四个 128 KiB result block，以便直接选择 raw ESP-DL 输出 case；此开销另外计入模型 arena 和输入缓冲区。产品应按真实 plan 缩小 completion/result/state 配额。

## ESP32-P4 资源测量

在示例中开启 `CONFIG_NATIVE_S0_BENCHMARK` 可运行有固定结束条件的插桩测试。默认关闭，保留原有冒烟测试。使用默认嵌入的四个模型，测量固定频率输入、双模型驻留与切换、停止时延及输入归还。请从 `S0_IDENTITY` 记录到 `S0_DONE`。未证实与模型执行重叠的样本不能证明执行中的停止时延。堆跟踪应单独运行。

沿用 P4X-EYE 固件的引导程序、只刷写应用时，需匹配 256 KiB L2 缓存和 128 字节缓存行。排队停止场景在首次推理前准备三份合成输入。后端开始执行后再提交两个 FIFO 请求和一帧最新输入。只有停止请求落在同一次后端调用区间内，样本才有效。

在两个版本的示例目录中分别按上文设置工作目录，使用各自全新的构建目录和 sdkconfig 运行以下命令。P4X-EYE 完整配置启用 64 位微秒计数器，预热 20 次、稳态采样 200 次、生命周期循环 100 次，每种停止场景尝试 100 次。另以 5 Hz 输入 40 帧、切换 100 轮，每种回调场景采样 100 次。请在对比报告中核实实际重叠样本数。

```sh
idf.py -B "$ESP_VISION_WORK_DIR/s0-full" -DIDF_TARGET=esp32p4 \
    -DSDKCONFIG="$ESP_VISION_WORK_DIR/s0-full/sdkconfig" \
    -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.s0-full" build
```

在源码仓库使用 `python tools/ci/compare_runtime_resources.py baseline.json candidate.json --output comparison.json`。清单字段见脚本说明，配对记录须来自同一设备。缩小采样量可用于排障，不能用于确认资源对比结果。比较规则只适用于这套基准。
