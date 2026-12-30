# ESP32-P4 Libs 单算子验证

该独立 ESP-IDF 测试使用 PSRAM 中的合成图像，需要带 PSRAM 的 ESP32-P4、关闭 Flash 加密并使用 USB Serial/JTAG。测试不依赖摄像头、显示屏或应用帧循环。

在无插桩的 MicroPython 固件上执行 `python_save.py`，在可写卷上选用不存在的文件名调用 `run_save("crop-test.jpg")`。测试覆盖灰度、RGB565 和 JPEG 裁剪、越界截取、源图不变及整图 JPEG 透传。成功时输出 `SAVE_ROI_PASS`，测试会清理自己创建的文件。

激活 ESP-IDF 环境后，在仓库根目录指定外部构建目录，仅构建测试应用。

```sh
export IDF_COMPONENT_MANAGER=0
test -n "$ESP_VISION_WORK_DIR" || exit 1
idf.py -C tools/tests/vision_libs_p4_accel -B "$ESP_VISION_WORK_DIR/p4-accel" \
    -D SDKCONFIG="$ESP_VISION_WORK_DIR/sdkconfig.p4-accel" -D IDF_TARGET=esp32p4 app
```

基础测试也支持 ESP32-S31-MOSAICO。使用 ESP-IDF 6.1 和独立的构建目录。S31 配置选用 CPU1 和 UART0。硬件编码输出标记为 `path=s31`，基础测试包含 1,000 次灰度连续编码。下文的 P4 诊断变体单独测试。

```sh
idf.py -C tools/tests/vision_libs_p4_accel -B "$ESP_VISION_WORK_DIR/s31-accel" \
    -D SDKCONFIG="$ESP_VISION_WORK_DIR/sdkconfig.s31-accel" -D SDKCONFIG_DEFAULTS=sdkconfig.s31 -D IDF_TARGET=esp32s31 app
```

请独占一块引导程序、分区布局和启动应用均兼容的开发板。将测试应用写入选定的应用分区，采集从复位到 `ACCEL_PASS` 的控制台输出。断言失败时打印 `ACCEL_FAIL` 并中止。每组 `CONTRACT` 测试中都会故意触发一次 JPEG 缓冲区不足的驱动提示。

## 输出说明

每对算子交替执行。 `TIME` 分别报告首次调用耗时，以及预热三次后 30 次调用的 P50 和 P95，单位为微秒。计时包含公开接口分派、必要的数据复制和缓存同步。输入准备、工作区查询、解码、结果比较和控制台输出均在计时区间外。

- `ENGINE` 测量使用 128 KiB 码流预算创建编码器的开销。 `HEAP` 通过局部最小剩余堆测量额外一次稳态编码。增量不含输入、调用方输出、上下文和栈，可能包含并发的系统活动。
- `JPEG` 使用相同的 RGB565 渐变与方格图像，质量为 40，采样为 4:2:0。链接包装函数检查软件分派。两路码流均须通过校验并解码到指定尺寸。平均 PSNR 将解码后的 RGB565 与源图比较，红、绿、蓝分别左移 3、2、3 位，峰值取 255。每张测试图要求超过 20 dB。字节数和 PSNR 对三种重复出现的图案取平均。
- `CONTRACT` 覆盖调用方容量不足、仅自然对齐的输入、AUTO 分派和实际 DMA 空间不足。测试专用的驱动包装函数模拟超时、长度越界、截断、EOI 后填充和重入。
- `DRAW` 使用 320×320 GRAY8 索引图及两张调色板，比较 1 倍和 1.5 倍绘制。通道为 -1 时先提取通道不改变结果，可选中 imlib 暂存路径作为基准。每对调用均逐字节比较完整输出，并报告两种工作区预留量。
- `SRM` 对比启用和强制关闭 PPA 的单位倍率 RGB565 裁剪，包装函数逐次验证分派。非单位倍率对比 Libs 最近邻缩放与直接调用 IDF SRM 的像素差异。仅单位倍率要求完全一致。

## P4 和 S31 JPEG 解码

使用新的构建目录，在上方任一构建命令中追加 `-D VISION_HW_JPEG_DECODE=1` 可单独运行原生解码测试。两组都调用 `esp_vision_libs_image_decode()`，按接口查询结果分配工作区。软件组通过链接包装函数跳过硬件后端。`DECODE_DISPATCH` 记录 IDF 驱动的提交与完整完成次数。计时包括驱动创建、销毁与最终像素复制。`DECODE` 按通道量化级比较固定渐变图与软件输出。`DECODE_PSNR` 以质量 75 编码前的渐变图为基准，按上文 RGB565 的扩展方式逐像素计算两路输出的峰值信噪比。`DECODE_SOAK` 对每种格式追加 1000 次解码，检查堆完整性并记录 DMA 堆水位。`DECODE_CONTRACT` 覆盖非完整 MCU 行、截断码流、模拟 DMA 部分写入后工作区足够及不足的两种情况、输入偏移和输出行填充。

在专用 Korvo CI 测试板上，设置 `ESP_VISION_TEST_BOARD=ESP32_S31_KORVO`、`ESP_VISION_TEST_IDF_IMAGE=release-v6.1`、`ESP_VISION_TEST_HARDWARE=1` 和 `ESP_VISION_TEST_JPEG_DECODE=1` 可运行仅写应用分区的原生测试。原生测试与正式固件验收共用同一块板的互斥锁。测量结果见 `native_jpeg_test_s31` 日志。

在 P4 或 S31 默认固件以及 P4 插桩固件上执行 `python_decode.py`，末尾追加 `run_decode()`。每组输出测试分组、完成次数（仅插桩版计数）、微秒单位的 P50/P95、相对于原始色条或灰度渐变的采样 PSNR 和 SHA-256 摘要。比较默认结果与第 1 组的摘要。确认出现 `FALLBACK_OK`，交替解码 1000 次后出现 `DECODE_PASS`。硬件计数只在插桩版校验。

`DECODE_RANGE` 检查跳过矩阵设置时的软件回退，以及独立 IDF 解码器是否保留自身的颜色转换。`run_decode()` 还会检查彩色 JPEG 的 32 级中性灰阶在绿色通道中是否仍然可区分。

接入摄像头后可单独调用 `run_camera()`。预热 3 帧后采集 30 帧 QVGA RGB565，每帧按质量 85、4:2:0 采样编码一次。插桩版对同一 JPEG 轮换执行软件解码（0）、IDF 有限范围硬解（4）和全范围硬解（1）。`CAM` 给出帧号、组别、压缩字节数、解码耗时（微秒）和相对于原始帧的 PSNR。默认在计时外逐像素计算，可能需要数分钟。可用 `run_camera(10, 37)` 快速采样。结果与场景有关。

## P4X-EYE 扩展诊断

准备两份同版本、已初始化子模块的检出。将 `DIAG` 指向可丢弃且未修改的副本，从源码检出运行 `python tools/tests/vision_libs_p4_accel/instrument.py "$DIAG"`。仅在诊断副本构建，使用全新的配置和构建目录。独立测试在上方命令追加 `-D VISION_P4_DIAGNOSTIC=1`。固件使用仓库的 `--board ESP32_P4X_EYE` 命令，保持正常的组件管理器设置。诊断配置启用可选内核，独立应用还启用条码。两个插桩镜像都不得发布。

只运行单个前台任务。A 禁用候选分派，B 允许分派。PIE 在汇编返回处计数，PPA 和固件 JPEG 在成功处计数，索引图合成记录 CPU 分支。掩码 1、2、4、8、16 分别代表 PIE、PPA、JPEG 编码、索引 CPU、JPEG 解码。计数单位是内部调用，复合算子可能仅部分阶段加速。`OP`、`SW` 使用微秒，`HELP` 每批运行 64 次并折算单次纳秒。`complete=0` 表示内存统计不完整。相机保留测试只操作所有权状态，未启动传感器。模拟停止失败后，PPA 在重启前保持关闭。

固件实测时依次拼接 `python_ab.py`、`python_sw.py`、`python_extra.py`，每次在末尾追加一个调用，通过已连接的 EV-MUX 会话执行。先执行 `run('all', 30)`，再分别执行 `sw`、`extra`、`orient` 和 `edges` 组。主机释放测试文件系统后，使用 `run('file', 30, path='/unique.jpg')` 和 `run('io', 30, path='/unique.bmp')` 测 JPG、BMP、PGM、PPM，逐次更换后缀。脚本拒绝覆盖已有文件。flush 用例要求预览队列可用，只检查编码。此配置预期内置调色板和 PNG 新编码不可用。

逐项核查 `PYEND` 和 `PYAB`，对照摘要、保护字节、命中掩码、中位数与 P95。JPEG 标记 `review` 时另查解码尺寸、采样、字节数和质量。两组编码结果均使用软件解码，抽取 512 点计算 PSNR。保存 RGB565 到 BMP 或 PPM 时，中间渲染步骤可命中 PIE 行拷贝，文件编码本身使用 CPU。Python 堆差值不含原生分配。结果仅代表当前配置，变更发布默认值前须另测默认构建。

单独执行 `soak()` 可检查 1,000 次阈值和 1,000 次灰度编码。flush 测试在每次计时前等待 130 ms，给预览队列留出传输时间。

## PPA 缓存分段测试

在插桩副本中使用独立构建目录，追加 `-D VISION_P4_PROFILE=1`，使用本测试默认的 128 字节 L2 缓存行配置。此选项切换到分段测试程序。每组 `COST` 包含软件对照 0、原 64 KiB 起优先 PPA 的策略 3 和当前分派 1。检查实际掩码、逐字节一致性和边界。偏移 16 保留 PIE 对齐但不满足 PPA 输出要求，偏移 2 两者都不满足。

各臂在计时前准备相同地址。`cold=0` 保留 CPU 刚写过的状态，`cold=1` 写回并失效，`cold=2` 只写回、不主动失效。大区域前部可能已经被逐出。驱动包装只累计长度至少 4096 字节的缓存调用。`wb` 包括附带失效的 C2M，`inv` 为驱动在 DMA 前单独执行的失效，`post` 为 Libs 在 DMA 后的失效。`engine` 为阻塞驱动内扣除上述图像缓存调用的时间，含提交和等待。`read` 在操作后单独计时，每 128 字节缓存行读取一个字节。分项以微秒报告中位数，总耗时另含 API 开销并单独计算分位数。

固件将 `python_ppa.py` 接在 `python_ab.py` 后，执行 `run_ppa(30, (0, 1, 3), only='320x240', controls=30)`，再分别替换为 `480x480`、`640x480`、`640x560`、`640x576` 和 `640x640`。最后三组仅测灰度整图与局部填充，覆盖双字节打包和阈值以下的回退。前三组另测从 X=7 开始且两端保留边界的填充。结果按参数中的臂顺序输出。逐一检查 `PPAEND`、掩码及独立构造的期望字节，包含 ROI 外全部像素。超时或 `PPAINCOMPLETE` 表示尚未完整覆盖。

## 独立构建和相机交接

每个变体使用单独的构建目录和 sdkconfig。以本测试的默认配置为起点，在 A 中关闭 `CONFIG_ESP_VISION_LIBS_PPA_SRM` 和 `CONFIG_ESP_VISION_LIBS_RGB565_PIE`。每次只选一组。

- `-D VISION_P4_RESOURCE=1` 测 13 个变换。B 只打开 PPA_SRM。另建第三个 B，加 `-D VISION_P4_RESOURCE_TRACE=1` 统计驱动成功次数。各任务使用独立的新栈，分别检查首次、稳态循环、销毁上下文和相机接管后的用量。共享驱动客户端仍在上下文统计范围之外。
- `-D VISION_P4_ROWCOPY=1` 测 RGB565 垂直翻转与不透明覆盖。B 只打开 RGB565_PIE。另建第三个 B，加 `-D VISION_P4_ROWCOPY_TRACE=1` 统计 PIE 完成行数。模式 0 重写两份输入和输出，模式 1 只重写有效输入和输出，模式 2 复用缓冲区并扰动一个输出字节。源偏移 2 字节检查移位加载，两侧均偏移 4 字节检查回退。插桩版还对照逐字节拷贝和保护区检查 768 组宽度、偏移与步幅组合。

固件将 `python_ppa.py` 接在 `python_ab.py` 后。无插桩版追加 `run_production()`，诊断版追加 `run_production(diagnostic=True)`。另跑 `run_soak()`，每项 480×480 操作检查 1000 次。A 使用 P4X-EYE 默认配置，B 同时启用 PPA_FILL、PPA_BLEND、PPA_SRM。A 已开启 RGB565_PIE 和 DRAW_FILL_PIE。在同一块板上依次运行 A1、B1、B2、A2，轮次间重启。将两个构建的 sdkconfig、esp-vision.bin 和 esp-vision.elf 分别放在结果目录的 pyA 和 pyB 中。

每轮以及诊断轮（TAG 为 D-bench）的 CLI inspect JSON 保存为 TAG-id.json，执行回执为 TAG.json，机器事件流为 TAG.ndjson。运行 `python production_report.py RESULTS_DIR > comparison.csv`。脚本检查运行中的 ELF 与两个生产镜像、开关差异、预期用例、独立像素校验、哨兵、输入完整性与诊断掩码。只有诊断轮统计派发。生产数据合并各臂原始样本，报告中位数及最近秩 P95，单位为微秒。降幅为正代表耗时下降，解释小幅变化时先看同臂漂移。

连接相机和屏幕后独立使用 `python_camera.py`。追加 `run_camera()` 执行三轮启停，或用 `run_camera(4, 250, 250000)` 跑 1000 帧 VGA。诊断版检查开流前与关流后的 PPA、流中的 PIE 及全程 JPEG 硬编。核对 CAMEND 和每次 CAMSTOP。前台循环调用屏幕接口，检查 JPEG 首尾、抽样解码尺寸与格式及缓冲区哨兵，不包含屏幕目视确认。用 `run_camera(2, 250, 175000, probe_gc=True)` 调查 JPEG 长尾。奇数轮每 16 帧在 JPEG 计时外回收，评估响应延迟时应计入单列的回收开销。

## 填充回退复测

独立测试选择 `-D VISION_P4_FILL=1`，初始关闭 PPA_SRM、PPA_FILL 和 DRAW_FILL_PIE。对照两项填充都关（A）、各开一项、两项都开（B）。无插桩构建按 A1、B1、B2、A2 跑四轮。另建 B 加 `-D VISION_P4_FILL_TRACE=1`，统计 PPA 成功和 PIE 实际完成的跨度数。每项检查独立构造的预期像素、边界与保护区，分开记录冷启动峰值、循环和驱动留存。出现异常重启、数据不完整或缺少 ACCEL_PASS 时不能判定通过。

固件在各生产构建运行 `run_production(fill_controls=True)`，在诊断版单独运行 `run_production(diagnostic=True, fill_controls=True)`。生产轮的标签在原名后加 `-check`，诊断轮使用 `D-check`，汇总脚本添加 `--fill-controls` 参数。12 项各计时 100 次。灰度 63 字节、RGB565 62 字节的行段保留标量，达到 64 字节的相邻宽度可用 PIE。基址偏移 2 字节时始终拒绝 PPA。此时紧排且整宽的填充可将整个跨度的对齐内部合并成一次 PIE 调用。先按这些条件核对次数，再判断收益。
