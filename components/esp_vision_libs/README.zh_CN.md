# ESP Vision Libs

**From Pixels to Perception**

[English](README.md) · [图像处理与编解码](docs/image-algorithms.zh_CN.md) · [模型与推理](docs/model-algorithms.zh_CN.md)

ESP Vision Libs 是面向 ESP32-P4、ESP32-S3 和 ESP32-S31 的**一站式高性能嵌入式视觉 AI 算法库**，涵盖图像处理、传统计算机视觉、深度学习推理与目标跟踪，贯穿从原始图像到视觉感知结果的完整处理流程。

C11 和 C++17 应用可以直接集成独立的 ESP-IDF 组件 `esp_vision_libs`，通过统一的同步 C 接口组合算法，自主管理缓冲区和每帧的处理流程。以工业检测相机为例，应用可以将 YUYV 转为 RGB565，检测缺陷、绘制轮廓，再将结果编码为 JPEG。Libs 根据芯片能力、编译配置和图像布局，利用向量指令、像素处理加速器（PPA）或硬件 JPEG 引擎加速相应算子。

从 [C 图像处理示例](examples/image_processing/README.zh_CN.md) 或 [C++ ESPDet 推理示例](examples/model_inference/README.zh_CN.md) 开始。两个示例均直接调用 Libs，无需 Python 或额外的调度组件。

## 如何使用 Libs

| 应用场景 | 接入方式 |
| --- | --- |
| 原生 C/C++ 应用 | 在应用自己的任务中直接调用 Libs，管理帧池，并为 Libs 上下文设置内存预算。 |
| 异步推理 | 加入 [ESP-VISION Runtime](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/native-framework/runtime/index.html)，用工作任务管理队列、选取最新帧或执行多阶段模型计划。 |
| 交互式原型验证 | [ESP-VISION](https://github.com/espressif/esp-vision) 的 MicroPython 固件是基于 Libs 构建的应用之一。它集成了相机、显示和上位机工具，方便开发者用 Python 在板上试验算法、验证处理流程。 |

## 主要功能

- **图像处理**覆盖从裁剪、缩放、像素格式转换和滤波，到绘制叠加层、编码 JPEG 的流程。
- **传统视觉算子**无需加载神经网络即可查找色块和线段、读取二维码和条码、定位 AprilTag。
- **模型推理**支持 ESP-DL 和 TensorFlow Lite Micro，可按模型选择分类、目标检测、姿态估计、OCR 或 NanoTrack 跟踪。各后端的功能开关见下方配置表。

## 环境要求

组件面向 ESP32-P4、ESP32-S3 和 ESP32-S31。P4/S3 使用 ESP-IDF 5.5 或更新版本；S31 使用支持该芯片的 ESP-IDF 版本（固定的 ESP-DL 依赖至少要求 6.0）。部分算子已在 P4X-EYE、S3-EYE 和 ESP32-S31 上实测。请按应用所用的芯片、ESP-IDF 版本和图像布局验证。

图像处理默认启用，其他后端通过 menuconfig 选择：

| 配置 | 能力 |
| --- | --- |
| `ESP_VISION_LIBS_IMAGE` | 像素、变换、滤波、绘图及统计 |
| `ESP_VISION_LIBS_DRAW_FILL_PIE`, `ESP_VISION_LIBS_DRAW_COMPOSITE_PIE` | 双核 S31 默认开启 PIE 矩形填充和灰度透明合成，仅供固定在 CPU1 的任务使用。其他任务和不符合条件的缓冲布局使用 C 实现。 |
| `ESP_VISION_LIBS_FEATURES` | Blob、线段、二维码、AprilTag 等传统特征 |
| `ESP_VISION_LIBS_CODEC` | 内存图像探测、解码和编码 |
| `ESP_VISION_LIBS_P4_JPEG_ENCODER` | 在启用 `ESP_VISION_LIBS_CODEC`、PSRAM 且未开启 Flash 加密的 P4 和 S31 上默认编译可复用硬件 JPEG 编码器。向 `esp_vision_libs_jpeg_encoder_encode_into()` 传入编码器句柄，空句柄使用软件编码。 |
| `ESP_VISION_LIBS_HW_JPEG_DECODER` | 在启用 PSRAM 且未开启 Flash 加密的 P4 和 S31 上，兼容的基线 JPEG 默认优先硬解。其他输入或硬解失败时使用软件。需要复现软件像素值时可关闭该选项。S3 始终使用软件解码。 |
| `ESP_VISION_LIBS_LEGACY_YUV422_CHROMA` | 恢复旧版反向色度解释。默认 YUYV 为 Y0 Cb Y1 Cr，YVYU 为 Y0 Cr Y1 Cb。 |
| `ESP_VISION_LIBS_BARCODE` | Code128、EAN/UPC 条码读取 |
| `ESP_VISION_LIBS_TFLITE` | TFLite Micro 原始推理及分类 |
| `ESP_VISION_LIBS_ESPDL` | ESP-DL 推理、检测、分类、姿态及 OCR |
| `ESP_VISION_LIBS_TRACKING` | NanoTrack，依赖 ESP-DL |
| `ESP_VISION_LIBS_PNG_DECODE` | PNG 解码，依赖 CODEC，默认关闭 |

启用后端时，Component Manager 将 ESP-DL 3.3.13 或 TFLite Micro 1.3.7 解析为私有依赖。关闭已解析的后端后，运行 `idf.py update-dependencies` 更新锁文件。模型由应用提供。使用 `esp_vision_libs_get_capabilities()` 查询已编译的操作。遇到不支持的格式、模型或执行模式时，相应的 API 返回 `ESP_VISION_LIBS_UNSUPPORTED`。

启用 PNG 解码时还会解析 `espressif/libpng` 1.6.59~1 和 `espressif/zlib` 1.4.0。调用方提供透明像素合成所用的 RGB 背景。解码器读取 PNG 默认图，APNG 也只返回默认图，不提供 PNG 编码。分发要求见[第三方声明](THIRD_PARTY_NOTICES.md)。

## 安装

版本发布到 `espressif` 命名空间后，可在应用目录添加依赖：

```sh
idf.py add-dependency "espressif/esp_vision_libs^0.1.0"
```

使用尚未发布的源码或候选包时，将解压后的组件复制到应用的 `components/esp_vision_libs`。从 Git 源码打包前需初始化 ZXing 子模块；分发包包含所需 ZXing 源码，无需 Git 仓库或 ESP-VISION 中的其他文件。

在应用组件中声明依赖：

```cmake
idf_component_register(SRCS "main.c" INCLUDE_DIRS "." REQUIRES esp_vision_libs)
```

包含 `esp_vision_libs/image/filter.h` 即可使用图像操作。示例演示创建上下文、灰度反相、检查输出及销毁上下文。版本发布后可通过以下命令下载。[图像处理示例](examples/image_processing/README.zh_CN.md)

```sh
idf.py create-project-from-example "espressif/esp_vision_libs=0.1.0:image_processing"
```

以上命令说明发布后的使用方式，不表示该版本已上传注册中心。

[C++ 模型推理示例](examples/model_inference/README.zh_CN.md) 嵌入应用提供的 ESPDet 模型，通过同一公共 ABI 演示元数据、调用者原始输出缓冲区、类型化检测和资源释放，不依赖 Python 或 Runtime。

## 模型加载与任务选择

原始推理和类型化任务使用同一个 `esp_vision_libs_model_config_t`，只设置 `backend`、`weights`、可选 `labels` 和 `arena_limit_bytes`。旧模型配置中的 `family`、`assets` 和 `asset_count` 字段已删除。预处理配置传给 `model_run_image` 或由调用方持有的任务配置，不再放在模型加载配置中。

包含所需的 `task/classification.h`、`task/detection.h`、`task/pose.h` 或 `task/ocr.h`，对已加载模型校验任务配置，再以调用方提供的输出缓冲区运行。普通任务无需单独的持久任务对象。NanoTrack 使用有状态 tracker，分别提供 template、search 和 head 三个模型资产。OCR 识别通过任务配置提供字典，字典与模型标签是不同数据。[模型与任务 API](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/native-framework/libs/usage.html)

模型和 tracker 句柄初始化为 NULL，加载/创建和卸载/销毁都传入句柄地址；借用的模型字节必须保持有效，直到释放成功。释放失败会保留句柄。所有子句柄释放后才能销毁上下文。C/C++ 应用直接调用这些公共 API，Python 对象转换和 VM 生命周期由固件绑定负责。

## API 与所有权

图像、推理和跟踪调用在调用方任务中完成。显式上下文预算覆盖库持有的缓冲区。部分 ESP-DL 和 ZXing 分配会使 `accounting_complete` 为 false。[API 指南及公共头文件](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/native-framework/libs/usage.html)

版本记录见 [CHANGELOG.md](CHANGELOG.md)。原创代码采用 [Apache-2.0](LICENSE)，随包第三方代码保留 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) 中列出的许可证及声明。

## 组件文档

ESP-VISION 编程指南提供[组件指南](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/native-framework/libs/index.html)和 [API 参考](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/native-framework/libs/reference.html)。

## 实板性能对比

以下数据来自独立 Libs。同一块板使用相同的合成输入，统计单次调用的耗时中位数（P50）。加速比为 C 参考实现耗时除以优化后耗时。区间来自两块 P4X-EYE，加速比在各板上分别计算。

```mermaid
---
config:
  xyChart:
    width: 840
    height: 400
  themeVariables:
    xyChart:
      plotColorPalette: "#90cdeb, #0876b5, #d84b17"
---
xychart-beta horizontal
    title "相对 C 基线的单算子加速比"
    x-axis ["P4 JPEG 480×480", "P4 JPEG 240×320", "S3 阈值压位图", "P4 索引图合成", "P4 YUYV 转 RGB565", "S31 YUYV 转 RGB565", "P4 RGB565 裁剪"]
    y-axis "加速比（倍）" 0 --> 24
    bar [22.14, 16.38, 4.39, 3.60, 2.68, 2.07, 1.36]
    bar [19.59, 12.79, 4.39, 3.57, 2.68, 2.07, 1.36]
    line [1, 1, 1, 1, 1, 1, 1]
```

橙线为 C 基线（1×）。深蓝色表示实测加速比，浅蓝色部分表示两块板之间的实测差距。

| 板卡 | 算子与图像尺寸 | C 基线（ms） | 优化后（ms） | 加速比 | 优化方式 |
| --- | --- | ---: | ---: | ---: | --- |
| P4X-EYE | RGB565 编码 JPEG，240×320 | 23.247–23.499 | 1.419–1.837 | 12.79–16.38× | 硬件 JPEG |
| P4X-EYE | RGB565 编码 JPEG，480×480 | 69.048–69.469 | 3.118–3.546 | 19.59–22.14× | 硬件 JPEG |
| P4X-EYE | 320×320 GRAY8 索引图合成到 480×480 RGB565 | 51.753–51.825 | 14.366–14.511 | 3.57–3.60× | C 直接查色与透明度混合 |
| P4X-EYE | RGB565 居中裁剪，640×640 到 480×480 | 5.278–5.394 | 3.886–3.960 | 1.36× | 像素处理加速器（PPA） |
| P4X-EYE | YUYV 转 RGB565，320×240 | 7.920 | 2.958 | 2.68× | PIE 向量指令 |
| S3-EYE | GRAY8 阈值压成独立 1 位位图，319×48，输入行跨度 319 字节 | 1.070 | 0.244 | 4.39× | Xtensa CP3 向量指令 |
| S31-MOSAICO | YUYV 转 RGB565，320×240 | 9.857 | 4.752 | 2.07× | PIE 向量指令 |

**如何理解这些数据**

- **JPEG** 使用相同的 RGB565 输入，质量为 40，采样为 4:2:0。C 编码器写入固定缓冲区。硬件路径复用 128 KiB 编码缓冲区，计时包含缓存同步、码流校验和输出拷贝。两路均成功解码。480×480 时，软件和硬件的平均峰值信噪比（PSNR）分别为 29.30 dB 和 28.52 dB。
- **合成与裁剪** 的输出均与参考实现逐像素相同。合成使用各 256 项的颜色表和透明度表。将 imlib 分阶段合成改为 C 逐行直接绘制后，该用例查询到的临时工作区需求从 565,032 字节降为零。PPA 数据仅适用于 1 倍裁剪，非单位缩放仍由软件采样。
- **向量算子** 以纯 C 标量路径为基线。YUYV 使用标准色度顺序、行间无填充。S3 使用单个阈值区间和独立输出缓冲区。小区域、行跨度和地址对齐情况都会影响收益。
- **测试条件** 为 P4 400 MHz、S3 240 MHz、S31 320 MHz。各路径计时 30 次，S3 为 100 次。JPEG、合成和裁剪使用 ESP-IDF 6.2-dev，P4 色彩转换和 S3 使用 5.5.6，S31 使用 6.1.1。测试未计入相机采集、模型推理、显示和 USB 传输，无法据此推算整机帧率。

在已启用编解码后端和 PSRAM 且未启用 Flash 加密的 P4/S31 构建中，默认编入可复用的硬件 JPEG 编码器。调用 `esp_vision_libs_jpeg_encoder_create()` 创建句柄，再用 `esp_vision_libs_jpeg_encoder_encode_into()` 重复编码。原有 `esp_vision_libs_jpeg_encode_into()` 保留无分配的软件实现。裁剪、P4/S31 色彩转换、S3 阈值处理分别对应 `ESP_VISION_LIBS_PPA_SRM`、`ESP_VISION_LIBS_CONVERSION_PIE`、`ESP_VISION_LIBS_S3_PIXEL_PIE`。图像示例提供 [P4](examples/image_processing/sdkconfig.p4-vector)、[S3](examples/image_processing/sdkconfig.s3-vector) 和 [S31](examples/image_processing/sdkconfig.s31-vector) 向量配置。硬件 JPEG 输入需位于支持 DMA 的 PSRAM 中，首地址按 16 字节对齐，图像尺寸满足完整编码块要求。输入不符合条件或硬件编码失败时回退软件，调用方的 JPEG 输出缓冲区无需 DMA 对齐。
