# C 图像处理示例

应用创建使用内部 RAM 的上下文，通过公共 C API 对八个 GRAY8 像素反相，逐字节检查输出并销毁上下文。不需要摄像头、模型或 PSRAM。应用源代码及配置均在本目录中，唯一组件依赖为 `espressif/esp_vision_libs`。

应用清单解析已发布的组件。使用本地源码或未发布的候选包时，在 `main/idf_component.yml` 的 `espressif/esp_vision_libs` 条目中添加 `override_path`，指向组件目录。

导出 ESP-IDF 环境后，在本示例目录执行：

```sh
: "${ESP_VISION_WORK_DIR:?Set an external build workspace}"
mkdir -p "$ESP_VISION_WORK_DIR/tmp"
export TMPDIR="$ESP_VISION_WORK_DIR/tmp" TMP="$ESP_VISION_WORK_DIR/tmp" TEMP="$ESP_VISION_WORK_DIR/tmp"
idf.py -B "$ESP_VISION_WORK_DIR/image-build" \
  -D SDKCONFIG="$ESP_VISION_WORK_DIR/image-sdkconfig" -D IDF_TARGET=esp32p4 app
```

按实际板卡设置 Flash 参数，并遵循板卡文档的分区布局烧录。预期串口输出为 `ESP_VISION_LIBS_IMAGE_PROCESSING PASS operation=0 cleanup=0`。图像后端不可用或输出不符时输出 FAIL。本例用于演示 API 与资源所有权，不用于性能评测。

在 P4 上处理较大图像时，可在新构建的配置命令中追加 `-D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.p4-vector"`。请固定任务所在核心，行首按 16 字节对齐，转换时提供独立的对齐输出。此可选配置启用灰度二分之一 AREA 缩小和穷举模板点积等实验性 PIE 内核。示例的八像素反相只测试功能。PPA 和 JPEG 需按应用的缓冲区及资源所有权要求单独选择。

在 ESP32-S3 上可用全新配置 `-D IDF_TARGET=esp32s3 -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.s3-vector"`，为符合条件的位运算、像素处理、中值和形态学开启 CP3。反相要求输入输出地址对 16 取余相同，且对齐后至少剩余 64 字节。双核构建请把调用任务固定在任一核心。行首地址与步幅均按 16 字节对齐，裁剪后也要检查。转换颜色时提供独立的对齐输出。奇数宽度的紧排灰度图压位时可能只有少数行命中，请先用实际负载测量再调整布局。

在双核 ESP32-S31 上使用 ESP-IDF 6.1，在全新构建目录中指定 `-D IDF_TARGET=esp32s31 -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.s31-vector"`。只有 CPU1 支持 PIE。该配置将主任务固定在 CPU1，启用 RGB565 算术、颜色转换、中值、形态学和阈值压位加速。双核 S31 的 Libs 还默认启用 PIE 实心矩形填充和灰度透明合成。单独创建的图像处理任务也需固定在 CPU1。建议行首按 16 字节对齐，转换时使用互不重叠的输入和输出。示例的八像素反相仅验证接口功能。
