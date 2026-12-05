# C++ 模型推理示例

独立 ESP-IDF 应用从 C++17 仅调用 Libs 公共 C ABI：加载嵌入的 ESPDet 模型，查询输出元数据，对 64×48 GRAY8 合成图像进行均值滤波并写入调用者画布，借用该画布的已初始化范围作为推理输入，将原生输出张量复制到调用者缓冲区，再用同一模型执行 ESPDet 任务，推理完成后将返回的源图坐标检测框画到该画布，最后先卸载模型再销毁 context。不需要 MicroPython、Runtime、摄像头、LCD 或文件系统。

提供适合所选芯片的 ESPDet `.espdl` 导出。ESP32-P4 可使用仓库中的 `models/espdet/pico/face/espdet_pico_224_224_face.espdl`。模型由应用单独提供，不打进组件发布包。本例使用 `MEMORY_COPY` 让 Libs 对齐并持有权重，不假定 IDF 嵌入二进制满足 `MEMORY_BORROW` 要求的 16 字节对齐。

应用清单选择已发布的 `espressif/esp_vision_libs` 组件。使用未发布候选时，在 `main/idf_component.yml` 对应依赖中添加指向已解包组件的 `override_path`。除了显式指定的模型文件，不需要 ESP-VISION 中其它位置的源码。

导出 ESP-IDF 环境后，在本示例目录执行：

```sh
: "${ESP_VISION_WORK_DIR:?Set an external build workspace}"
: "${ESP_VISION_MODEL:?Set the absolute path to the target ESPDet model}"
mkdir -p "$ESP_VISION_WORK_DIR/tmp"
export TMPDIR="$ESP_VISION_WORK_DIR/tmp" TMP="$ESP_VISION_WORK_DIR/tmp" TEMP="$ESP_VISION_WORK_DIR/tmp"
idf.py -B "$ESP_VISION_WORK_DIR/model-build" \
  -D SDKCONFIG="$ESP_VISION_WORK_DIR/model-sdkconfig" \
  -D ESP_VISION_LIBS_EXAMPLE_MODEL="$ESP_VISION_MODEL" -D IDF_TARGET=esp32p4 app
```

默认启用 ESP-DL、PSRAM、较大的单应用分区和 USB Serial/JTAG 控制台。刷写前按实际板卡设置 PSRAM、Flash 和分区；仅应用更新要求已安装的应用偏移与分区容量匹配所选构建，本例不会安装分区布局。默认资源预算面向小型 P4 ESPDet 模型：1 MiB PSRAM 工作区、4 MiB persistent PSRAM、4 MiB 模型 arena 上限。这些是示例预算，不是任意模型的需求，也不约束所有后端分配。

输入像素为 `(x * 3 + y * 5) & 255`。预处理使用 mean 0、std 255、不交换通道、最近邻采样，以及 pad 114 的 letterbox。原始输出保留模型 dtype 和量化，FNV-1a 校验和仅概括字节，不表示概率。检测阈值为 score 0.5、NMS 0.7、最多 10 项；合成图像没有检测结果也是正常结果。

成功时最后输出 `ESP_VISION_LIBS_MODEL_INFERENCE PASS operation=0 unload=0 destroy=0`，之前显示模型元数据、各输出的字节数/校验和以及源图像坐标中的检测框。FAIL 会显示操作和清理状态；清理失败会保留静态句柄，模型尚未释放时不会销毁父 context，实际应用自行选择恢复策略。本例演示同步接入和所有权，不用于检测精度或性能评测。

均值滤波半径为 1；借用视图不分配内存也不复制像素，模型预处理仍可能转换输入。输出中的 CANVAS 校验和对应绘框后的画布。
