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
