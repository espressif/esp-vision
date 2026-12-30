# 独立 Libs 契约测试

在仓库根目录使用 ESP-IDF 5.5 构建，默认目标为 ESP32-P4X-EYE。默认配置要求 P4 芯片版本至少为 3.01、16 MB 闪存、PSRAM 和 USB Serial/JTAG 控制台。只刷写应用时还需确认 factory 分区偏移及引导程序的 SRAM 布局。默认使用 256 KiB L2 缓存和 128 字节缓存行，与 P4X-EYE 固件一致。

```sh
idf.py -C tools/tests/vision_libs_validation -D IDF_TARGET=esp32p4 build
```

应用复用 `tools/tests/vision_libs_s2` 中面向公共 C 接口的用例。11 组图像测试覆盖像素、转换、滤波、阈值压位与计数、统计、算术、绘制、RGB888、工作区边界及组合操作。另两组使用仓库内的量化正弦模型和人物分类模型。CMake 会校验模型哈希，分类测试单独链接 TFLite Micro 进行交叉验证。

默认运行应以 `ESP_VISION_LIBS_VALIDATION PASS groups=13 failures=0` 结束。可在 Libs public contract validation 菜单中选择单组定位问题。未选任何组会报错。此应用只检查正确性，芯片加速验证见 `tools/tests/vision_libs_target`。
