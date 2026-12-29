# P4X-EYE 姿态推理对照

在已启用 ESP-IDF 环境的仓库根目录构建。无插桩计时与诊断构建请使用不同的输出目录。独立应用内嵌仓库的 160×160 YOLO11n 姿态模型。使用带 PSRAM、16 MiB Flash 的 P4X-EYE。在只刷应用前，确认板上 factory 应用位于 0x10000，分区容量足够。

```sh
app=tools/tests/vision_pose
out="${ESP_VISION_WORK_DIR:?}/native-pose"
idf.py -C "$app" -B "$out" -D IDF_TARGET=esp32p4 -D SDKCONFIG="$out/sdkconfig" -D POSE_TRACE=OFF app
idf.py --board ESP32_P4X_EYE -B "$ESP_VISION_WORK_DIR/firmware-pose" build
```

记录 SDK 版本、sdkconfig、ELF 摘要和模型 SHA-256。保存独立应用的 USB Serial/JTAG 日志。运行固件时，先将 `MODEL` 设为板上已核对摘要的同一模型路径，再通过 Device Core 在内存中执行 `python_pose.py` 并保存 Python 输出。各模式默认预热一次，计时三次。可将 CMake 变量 `POSE_RUNS` 与 Python 全局变量 `RUNS` 设为相同的正整数，并在 `python tools/tests/vision_pose/report.py native.log firmware.log` 后追加 `--runs N`。

测试使用 320×240 RGB565 黑图和字节值循环递增的图像。对后者使用零阈值产生非空输出，核对结果顺序及 17 个关键点。检测准确率需另用真人图像验证。Python 端还比较完整返回值，并在回调中覆盖原图。中断用例在 Python 中抛出 `KeyboardInterrupt`，实际中断和复位另测。

诊断构建分别给独立应用添加 `-D POSE_TRACE=ON`，给固件添加 `-D CMAKE_PROJECT_INCLUDE="$PWD/tools/tests/vision_pose/firmware.cmake"`，运行报告脚本时加 `--trace`。CMake 脚本仅对构建副本插桩，诊断固件仅用于随附的单模型程序。固件 TRACE 行依次给出回调模式标志、虚拟机和推理核号、推理和虚拟机任务的栈剩余最低字节数，以及预处理、推理、后处理、快照复制、工作任务、虚拟机等待（含回调）和结果封装的微秒数。部分时间段重叠。独立应用 POSE 行在三段计时后给出两核 ESP-DL 工作线程调度次数。HEAP 行报告剩余内存和最大连续块。P50/P95 按最近秩法计算，每秒完成次数按各次调用耗时之和计算，排除预热和日志。延迟对照使用无插桩构建。
