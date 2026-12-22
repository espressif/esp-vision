<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/_static/ESP-VISION_logo_dark.svg">
    <source media="(prefers-color-scheme: light)" srcset="docs/_static/ESP-VISION_logo.svg">
    <img src="docs/_static/ESP-VISION_logo_adaptive.svg" alt="ESP-VISION logo" width="960">
  </picture>
</p>

# ESP-VISION

[![Device Core npm version](https://img.shields.io/npm/v/%40esp-vision%2Fdevice-core?logo=npm&label=Device%20Core)](https://www.npmjs.com/package/@esp-vision/device-core) [![Device CLI npm version](https://img.shields.io/npm/v/%40esp-vision%2Fdevice-cli?logo=npm&label=Device%20CLI)](https://www.npmjs.com/package/@esp-vision/device-cli) [![Knowledge MCP npm version](https://img.shields.io/npm/v/%40esp-vision%2Fknowledge-mcp?logo=npm&label=Knowledge%20MCP)](https://www.npmjs.com/package/@esp-vision/knowledge-mcp) [![Plugin npm version](https://img.shields.io/npm/v/%40esp-vision%2Fplugin?logo=npm&label=Plugin)](https://www.npmjs.com/package/@esp-vision/plugin) [![License](https://img.shields.io/github/license/espressif/esp-vision?label=License)](LICENSE)

**Low-Code Edge AI & Computer Vision Framework for Espressif SoCs**

[English](README.md) | [简体中文](README_ZH.md)

## 概述

ESP-VISION 是面向乐鑫 SoC 的低代码端侧 AI 与计算机视觉框架，深度整合了摄像头采集、图像处理、视频编解码、网络传输、模型部署和 AI 推理等核心能力，并提供统一标准化的 Python 接口，赋能开发者快速构建集视觉采集、智能识别、画面显示与流媒体传输于一体的边缘应用。

- 为受支持的芯片和开发板统一提供标准化的 Python 接口，覆盖摄像头采集、图像输入、显示、视频编码、预览与推流，支持低代码应用开发。
- 提供绘图、滤波、颜色追踪、特征检测、二维码、条码和 AprilTag 等图像处理能力。
- 基于 ESP-DL 提供目标检测、姿态估计和图像分类等 AI 推理能力，并简化端侧模型部署流程。
- 底层高效的 C/C++ 基础组件深度协同芯片的多媒体外设与硬件加速模块，切实保障应用的高效与实时运行性能。
- 可通过 VSCode 上位机工具、[Web IDE](https://ide.vision.espressif.com/)、独立 [Device CLI](host/device-cli/README.md)，或通过官方[插件](host/esp-vision-plugin/README.md)接入受支持的 AI 客户端，并使用 `idf.py` 管理固件构建。

**文档中心**：

- [中文](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/)
- [English](https://docs.espressif.com/projects/esp-vision/en/latest/)

## [安装 ESP-VISION 插件](https://vision.espressif.com/#workflow)

按下表选择你使用的 AI 助手。通过命令行安装时，请先安装 Node.js 22 或更高版本，再在终端运行对应的 `npx` 命令。

| AI 助手 | 快速安装 |
| --- | --- |
| Codex | [从 ChatGPT 安装](https://chatgpt.com/plugins/plugin_asdk_app_6b0956d013048191a9794e3cd6b6f7f6?open_in_app)，如有提示，点击 **Open in desktop app**。使用 Codex CLI 时也可运行 `npx -y @esp-vision/plugin install codex`。 |
| Claude Code | 安装 Claude Code CLI 后，运行 `npx -y @esp-vision/plugin install claude`。 |
| WorkBuddy | 在应用市场搜索 `esp-vision`，安装 **嵌入式视觉开发专家 \| ESP-Vision AI视觉**。如需手动接入，运行 `npx -y @esp-vision/plugin install workbuddy`，再按生成的 `INSTALL.md` 完成配置。 |
| QoderWork | 在应用市场搜索 `esp-vision`，安装 **ESP-Vision 嵌入式 AI 视觉开发**。 |
| Cursor | [下载 Cursor 插件 ZIP](https://github.com/espressif/esp-vision/releases/download/2026.11.14/esp-vision-cursor-0.2.0.zip)，解压后将完整的 `esp-vision` 文件夹复制到 `~/.cursor/plugins/local/`，然后重新加载 Cursor。 |

安装后新建会话，试试下面的提示词，无需连接开发板。

> 请用 ESP-VISION 固件 2026.11.14 的官方示例，解释如何拍照并将照片保存到 SD 卡。

要在开发板上运行代码，请使用本地会话，确保电脑已安装 Node.js 22 或更高版本，并能通过 USB 串口或 TCP 访问开发板。接入步骤和示例见 [AI 开发指南](docs/zh_CN/how-to/esp-vision-plugin.rst)。

## EV-MUX：主机通信

EV-MUX v4 为 IDE、主机工具及独立 Agent 适配器提供发现、控制、带帧格式的 Python 交互和 JPEG 预览。开发板启用的 `usj`、`usb`、`uart`、`tcp` 链路共用唯一 owner 会话，由该会话同时拥有 user/debug 两条 stream。

[通信系统与 EV-MUX](docs/zh_CN/communication/index.rst) 是详细说明入口，涵盖 [console/日志架构](docs/zh_CN/communication/architecture.rst)、[接口与板级配置](docs/zh_CN/communication/interfaces.rst)、[所有权与恢复](docs/zh_CN/communication/sessions.rst)、[线上协议](docs/zh_CN/communication/wire-protocol.rst)、文件、预览、Wi-Fi 配置及验收。

v4 继续使用 `EVMUX/1` 帧格式。主机必须显式接管并保活，不支持 `route.bind`/`route.auto`。可用接口以运行时 `capabilities` 为准；当前 TCP 实现不提供认证或加密。

## 方案架构

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/_static/esp-vision-architecture.svg">
  <source media="(prefers-color-scheme: light)" srcset="docs/_static/esp-vision-architecture-light.svg">
  <img src="docs/_static/esp-vision-architecture-adaptive.svg" alt="ESP-VISION 分层架构" width="960" height="1048">
</picture>

IDE 和自定义 SDK 应用直接使用 Device Core。AI 客户端与独立 Agent 使用插件的 Skill，通过内置 Device CLI 在本地操作设备，并通过 HTTPS 查询官方在线 Knowledge MCP。Device CLI 调用 Device Core，SDK 再通过 EV-MUX 与设备固件通信。各层职责见 [许可证清单](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/license/index.html)。

[许可证清单](docs/zh_CN/license/index.rst)记录了上游组件与适配文件，包括用于 EV-MUX 会话隔离、保留 MIT 许可证的 MicroPython 执行与线程 overlay。

## 主机工具包

各 npm 包独立维护版本，与固件发布标签无关。顶部徽章动态显示 npm 上公开的 `latest` 版本。

| npm 包 | 职责 | 文档 |
| --- | --- | --- |
| [@esp-vision/device-core](https://www.npmjs.com/package/@esp-vision/device-core) | 主机 SDK，负责会话、Python、文件、抓图及固件操作 | [Device Core](host/device-core/README.md) |
| [@esp-vision/device-cli](https://www.npmjs.com/package/@esp-vision/device-cli) | 基于 Device Core 的独立 `esp-vision-device` 命令 | [Device CLI](host/device-cli/README.md) |
| [@esp-vision/knowledge-mcp](https://www.npmjs.com/package/@esp-vision/knowledge-mcp) | 知识服务与版本化快照，支持 stdio 和 HTTP 传输 | [Knowledge MCP](host/knowledge-mcp/README.md) |
| [@esp-vision/plugin](https://www.npmjs.com/package/@esp-vision/plugin) | 为 Codex、Claude Code、WorkBuddy 提供 Skill、内置 Device CLI 和官方在线 Knowledge MCP 配置 | [插件安装](host/esp-vision-plugin/README.md) |

源码构建还提供独立的 WorkBuddy Expert、QoderWork 和 [Cursor Plugin 导出包](host/esp-vision-plugin/cursor/MAINTAINER.md)，复用随包 CLI 与 Skill。Cursor 本地测试使用 `~/.cursor/plugins/local/`；各宿主仍需分别验证安装和激活。

官方插件连接 `https://mcp.vision.espressif.com/mcp`，统一维护在线知识。Knowledge npm 包也支持自行部署。

## 快速开始

环境要求：ESP32-P4/S3 使用 ESP-IDF v5.5.6，ESP32-S31 使用 release/v6.1（已 source `export.sh`，`idf.py` 可用），以及一块 [受支持的开发板](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/target-support/index.html)。

```bash
git clone --recursive https://github.com/espressif/esp-vision.git esp-vision
cd esp-vision
idf.py --board ESP32_P4X_EYE -p /dev/ttyACM0 build flash monitor
```

- `--board ESP32_P4X_EYE`：选择开发板配置；需要使用其他开发板时，请将 `ESP32_P4X_EYE` 替换为受支持的开发板。
- `-p /dev/ttyACM0`：选择设备端口；请将 `/dev/ttyACM0` 替换为开发主机识别到的端口。
- `build`：配置项目并编译固件。
- `flash`：将生成的固件镜像烧录到所连接的设备。
- `monitor`：烧录后打开串口终端；按 `Ctrl-]` 退出。

使用支持自动下载的 ESP-VISION 固件时，将 `-p` 指向运行态 USB-OTG CDC 串口。先关闭串口客户端并弹出板上的 USB 磁盘。`flash` 和 `app-flash` 会自动进入 ROM 下载模式，无需按 BOOT 或安装 `esp-vision-device`。仅更新应用前，请确认分区布局和启动选择匹配。详见[USB-OTG 烧录与故障排查](docs/zh_CN/get-started/index.rst#idf-usb-otg-flash)。

> 注意：在 Windows 平台编译时，需要安装 [Visual Studio Build Tools](https://learn.microsoft.com/zh-cn/cpp/build/building-on-the-command-line?view=msvc-170)，用于生成 MicroPython 主机侧工具 `mpy-cross.exe`。在 Visual Studio Build Tools 安装器中，请勾选 “Desktop development with C++”（使用 C++ 的桌面开发）工作负载，并确认已勾选 “MSVC v143 - VS 2022 C++ x64/x86 build tools” 组件。

## ESP-IDF 兼容性

CI 构建和发布固件使用以下开发板与 IDF 组合：

| 开发板 | ESP-IDF 依赖 | CI 镜像 |
| --- | --- | --- |
| ESP32-P4 和 ESP32-S3 开发板（包括 `TEMPLATE`） | **v5.5.6** | `espressif/idf:v5.5.6` |
| ESP32-S31 开发板（`ESP32_S31_CHATBOT`、`ESP32_S31_KORVO`、`ESP32_S31_MOSAICO`） | **release/v6.1** | `espressif/idf:release-v6.1` |

运行 `idf.py` 前，请使用对应的 ESP-IDF checkout 并 source 其 `export.sh`。v5.5.6 固定到补丁版本；`release/v6.1` 跟随 S31 所需的 6.1 维护分支。其它 IDF 版本（包括更新的补丁版本、release/v6.0 和 master）不在此 CI 验证矩阵内。ESP-IDF 或托管组件的 API 变更可能导致配置/编译失败、运行行为变化，或改变 MicroPython 暴露的 Python API；使用这些版本时，可能需要适配源码、overlay 或依赖，并单独进行硬件验证。

当前 overlay 在 v5.5.6 下启用 SSL/TLS、`cryptolib`、WebSocket、socket events，以及芯片支持时的 `machine.I2S`、PCNT 和 I2C target 模式。这些可选功能在 6.1 构建中仍保持关闭；使用前应检查实际固件。两个构建的 ESP-VISION EV-MUX 运行态均不支持传统 MicroPython WebREPL，其终端与文件协议未接入唯一 owner 会话、租约和 VM 代次校验。网络控制请使用 Device Core 的 TCP 连接；仅启用 WebSocket 或 `_webrepl` 编译选项不代表 WebREPL 服务可用。

## 效果演示

|||
| --- | --- |
| Hand Detect | Cat Detect |
| ![Hand Detect demo](https://dl.espressif.com/AE/esp-vision/hand-detection.gif) | ![Cat Detect](https://dl.espressif.com/AE/esp-vision/cat-detection.gif) |
| AprilTag | Canny |
| ![AprilTag demo](https://dl.espressif.com/AE/esp-vision/apriltag.gif) | ![Canny demo](https://dl.espressif.com/AE/esp-vision/edge-detection.gif) |
| Color Detect | QR Code |
| ![Color detection demo](https://dl.espressif.com/AE/esp-vision/color-recognition.gif) | ![QR code demo](https://dl.espressif.com/AE/esp-vision/qr-code-recognition.gif) |
|||

## 问题反馈

ESP-VISION 的功能问题统一提交到 [espressif/esp-vision GitHub Issues](https://github.com/espressif/esp-vision/issues)，包括 IDE、官网、Host Device Core 和固件问题。疑似安全问题请按照 [SECURITY.md](SECURITY.md) 中的说明私下报告。请先搜索已有问题，再选择下面四类表单之一，四类表单统一使用英文。

| 分类 | 范围 | 报告入口 |
| --- | --- | --- |
| IDE | 编辑器、项目、界面、预览及烧录流程 | [报告 IDE 问题](https://github.com/espressif/esp-vision/issues/new?template=ide.yml) |
| 官网 | 官网页面、文档、下载、链接及 MCP 知识 | [报告官网问题](https://github.com/espressif/esp-vision/issues/new?template=website.yml) |
| Host Device Core | 主机连接、EV-MUX 会话、RPC、传输及重连 | [报告 Host Device Core 问题](https://github.com/espressif/esp-vision/issues/new?template=host-device-core.yml) |
| 固件 | 编译、启动、崩溃、摄像头、显示、存储及设备端 API | [报告固件问题](https://github.com/espressif/esp-vision/issues/new?template=firmware.yml) |

每类表单均包含环境与版本信息、复现步骤、预期行为、实际行为及相关日志或附件。不确定分类时，请选择最接近的一类，并描述出问题的操作流程。表单源文件位于 [`.github/ISSUE_TEMPLATE/`](.github/ISSUE_TEMPLATE/)。

## 安全与使用范围

ESP-VISION 面向开发、评估、原型验证和个人 DIY 项目。仓库中的固件、开发板配置和示例用于开发参考，并非面向客户量产的 SDK 或可直接用于量产的配置。ESP-VISION 目前不在乐鑫漏洞赏金计划范围内。

EV-MUX TCP 接口用于可信本地网络中的无线调试，不提供对端身份认证或传输加密。能够访问该接口的客户端可取得空闲会话并控制设备，包括上传文件和运行脚本。请使用隔离且参与者可信的开发网络，不需要无线调试时应禁用 TCP 传输。信任边界、配置建议、赏金范围及私下报告渠道详见 [SECURITY.md](SECURITY.md)。

## 资源

- [Device Core SDK 与 API 参考](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/device-core/index.html)

- [芯片与开发板支持](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/target-support/index.html)
- [Web IDE](https://ide.vision.espressif.com/)
- [示例](example/)
- [客制化固件功能](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/how-to/customize-firmware.html)
- [许可证清单](https://docs.espressif.com/projects/esp-vision/zh_CN/latest/esp32p4/license/index.html)
