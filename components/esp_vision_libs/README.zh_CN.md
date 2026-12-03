# ESP Vision Libs

[API 参考](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/native-framework/libs/reference.html) 索引公共声明和功能开关，函数签名与参数说明直接维护在头文件中。Libs 不提供帧池或 executor API，它们属于消费者/平台。输出提交和失败保留规则见 [结果发布约定](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/native-framework/libs/usage.html)。

`esp_vision_libs` 通过同步 C ABI 提供图像处理、推理和跟踪。应用持有输入和输出缓冲区，上下文持有带预算的内部 RAM 和 PSRAM 工作区及库资源。公共头文件支持 C11 和 C++17。

[图像、编解码与传统视觉基础](docs/image-algorithms.zh_CN.md) · [模型与推理基础](docs/model-algorithms.zh_CN.md)

## 环境要求

组件面向 ESP32-P4、ESP32-S3 和 ESP32-S31。P4/S3 使用 ESP-IDF 5.5 或更新版本；S31 使用支持该芯片的 ESP-IDF 版本（固定的 ESP-DL 依赖至少要求 6.0）。当前真机验证覆盖 P4X-EYE 和 ESP-IDF 5.5.4，其他芯片及版本组合需要独立验证。

图像处理默认启用，其他后端通过 menuconfig 选择：

| 配置 | 能力 |
| --- | --- |
| `ESP_VISION_LIBS_IMAGE` | 像素、变换、滤波、绘图及统计 |
| `ESP_VISION_LIBS_FEATURES` | Blob、线段、二维码、AprilTag 等传统特征 |
| `ESP_VISION_LIBS_CODEC` | 内存图像探测、解码和编码 |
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

版本记录见 [CHANGELOG.md](CHANGELOG.md)。原创代码采用 [Apache-2.0](LICENSE)，随包第三方代码保留 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) 中列出的许可证及声明。[English](README.md)。

## 组件文档

ESP-VISION 编程指南提供[组件指南](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/native-framework/libs/index.html)和 [API 参考](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/native-framework/libs/reference.html)。
