# ESP Vision Libs

[公开入口头文件](include/esp_vision_libs.h)列出了功能开关，[上下文接口](include/esp_vision_libs_context.h)说明内存管理。各操作头文件说明输入所有权、输出容量和返回值。

`esp_vision_libs` 通过同步 C ABI 提供图像处理和传统计算机视觉。应用持有输入和输出缓冲区，上下文持有带预算的内部 RAM 和 PSRAM 工作区及库资源。公共头文件支持 C11 和 C++17。

[图像、编解码与传统视觉基础](docs/image-algorithms.zh_CN.md)

## 环境要求

组件面向 ESP32-P4、ESP32-S3 和 ESP32-S31。P4/S3 使用 ESP-IDF 5.5 或更新版本；S31 使用支持该芯片的 ESP-IDF 版本。当前真机验证覆盖 P4X-EYE 和 ESP-IDF 5.5.4，其他芯片及版本组合需要独立验证。

图像处理默认启用，其他后端通过 menuconfig 选择：

| 配置 | 能力 |
| --- | --- |
| `ESP_VISION_LIBS_IMAGE` | 像素、变换、滤波、绘图及统计 |
| `ESP_VISION_LIBS_FEATURES` | Blob、线段、二维码、AprilTag 等传统特征 |
| `ESP_VISION_LIBS_CODEC` | 内存图像探测、解码和编码 |
| `ESP_VISION_LIBS_BARCODE` | Code128、EAN/UPC 条码读取 |
| `ESP_VISION_LIBS_PNG_DECODE` | PNG 解码，依赖 CODEC，默认关闭 |

使用 `esp_vision_libs_get_capabilities()` 查询已编译的操作。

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

## API 与所有权

图像处理调用在调用方任务中完成。显式上下文预算覆盖库持有的缓冲区。部分 ZXing 分配会使 `accounting_complete` 为 false。

版本记录见 [CHANGELOG.md](CHANGELOG.md)。原创代码采用 [Apache-2.0](LICENSE)，随包第三方代码保留 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) 中列出的许可证及声明。[English](README.md)。
