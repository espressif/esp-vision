# 原生模型实板测试

从已安装的 Libs 归档构建 `inference` 消费者配置。测试嵌入仓库里的 face detector 和 Sine 模型。P4 应用运行 M1，各后端执行十轮加载、推理和释放，核对独立 Sine 量化参考，记录 face 原始张量指纹。接受 M1 前应将 face 指纹与冻结候选的约定参考比较。S31 应用运行 M2，验证预算不足时资源保持不变，并完成三轮新上下文恢复。

M2 保留五条 `NATIVE_MODEL_WORKSPACE` 记录，依次核对返回值 `0, 3, 0, 0, 0`、预留前后的 PSRAM 持有内存峰值和最大连续空闲块。四次预留成功各应报告 `NATIVE_MODEL_WORKSPACE_DUPLICATE status=1`，以及推理后含持有内存峰值和最大连续空闲块的 `NATIVE_MODEL_WORKSPACE_INFERENCE`。内存数值以字节计。测试还检查重复准备保持持有内存不变、同一上下文中的峰值不下降。

烧录前确认应用、板卡和布局。记录归档和模型指纹，使用 `tools/ci/check_native_target_log.py` 解析串口日志并选择 M1 或 M2。

使用 `--inference-backends espdl` 或 `--inference-backends tflite` 验证各后端能独立解析安装包。这些配置的 P4 控制台分别报告 M_ESPDL 或 M_TFLITE。M1 需要两个后端。
