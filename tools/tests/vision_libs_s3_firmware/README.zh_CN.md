# ESP32-S3-EYE 固件验证

使用已获授权且独占的 ESP32-S3-EYE，确认应用分区兼容、PSRAM 为 8 MiB、CPU 为 240 MHz。保留原应用及分区布局。通过 EV-MUX 在单个前台任务中执行，脚本不读写设备文件。只有相机测试会启动传感器和 LCD，画面不保存、不回传。

## 构建

三个构建使用相同的代码版本、ESP-IDF 和板级命令 `idf.py --board ESP32_S3_EYE build`，分别使用独立构建目录和 SDK 配置。在结果目录下对应的子目录中保存 `esp-vision.bin`、`esp-vision.elf` 和 `sdkconfig`。

- `A` 关闭五个 `CONFIG_ESP_VISION_LIBS_S3_*_PIE` 开关。
- `B` 按 S3-EYE 板级默认值开启 BITWISE、PIXEL、MORPHOLOGY、MEDIAN 和 INVERT。
- `D` 使用 B 的配置。从源仓库执行 `python tools/tests/vision_libs_s3_firmware/instrument.py "$DIAG"`，目标为同版本、未修改、可丢弃的独立检出目录。在目标目录中构建诊断固件。脚本会加入私有计数器。禁止交付 D 固件。

D 的 `image._ab(0)`、`image._ab(1)` 和 `image._ab(3)` 分别清空计数器并选择纯 C、四开关路径或包含 INVERT 的五开关路径。`image._ab()` 返回已执行到返回指令的汇编调用次数，`image._ab(2)` 表示是否至少命中一次。计数可能对应整块、逐行或组合算子中的一个阶段。例如 SIMPLE 边缘检测可在腐蚀后处理阶段命中 CP3。伪彩接口传入 `color_palette=None` 仅测普通转换，自定义调色板用例才覆盖查表。

模式 3 启用 INVERT 后，对齐和偏移 2 字节的 `invert` 与 `negate` 均为原位操作，每帧必须完成一次 CP3 调用。四开关对照构建使用 C 反相，该构建的 B1 和 B2 不传 `with_invert=True`。主机按有效配置校验分派，五开关构建还会单独核对 D-invert。

`gray.binary.tail` 用例执行原位压位。图像首地址对齐时，159、319、321 像素宽的 48 行均应逐行命中 CP3。测试逐字节核对行尾未用位、行填充及压位图以外保留的原始字节。7×1 小图仍走标量路径。

## 执行

每轮脚本以 `device.py` 开始，按表拼接附加文件，再另起一行追加调用。各轮独立执行，D、A1、B1、B2 和 A2 使用同一块板，其中 A1 和 A2 使用 A，B1 和 B2 使用 B。预算单位为毫秒，传输时间另计，必须保留完整输出。

| 轮次 | 附加文件 | 调用 |
| --- | --- | --- |
| D、A1、A2 | | `run(budget_ms=230000)` |
| B1、B2 | | `run(budget_ms=230000, with_invert=True)` |
| D-invert | | `run(n=100, invert=True)` |
| D-soak、A1-soak、B2-soak | stress.py | `run_soak(budget_ms=225000)` |
| D-cam | stress.py | `run_camera(4, 250, 240000)` |
| A1-cam、B2-cam | stress.py | `run_camera()` |
| A1-jgc、B2-jgc | jpeg_gc.py | `run_jpeg_gc(n=100, budget_ms=180000)` |

将 CLI 收据写入结果目录的 `runs/` 子目录。每轮保存 `inspect --fields identity,runtime --json` 的 `<tag>-id.json`，以及 `python --file SCRIPT --completion wait --max-output-chars 350000 --timeout 285000 --json` 的标准输出 `<tag>.json` 和标准错误 `<tag>.ndjson`。将所有 `python.output` 事件的 `data` 依次拼成 `<tag>.out`。在本目录下用 Python 3.9 或更高版本执行主机校验。

```sh
python report.py "$RESULTS" --tag D
python report.py "$RESULTS" --tag D-invert --invert --n 100
python stress_report.py "$RESULTS" > "$RESULTS/stress.csv"
python report.py "$RESULTS" > "$RESULTS/operators.csv"
python jpeg_report.py "$RESULTS" A1-jgc B2-jgc > "$RESULTS/jpeg.csv"
```

## 判读

算子脚本在计时外恢复输入，D 交替交换两组调用顺序。排除三次预热后保留每次调用的微秒数。逐次检查结果、图像元数据、保护区和只读输入。主机以 `reference.py` 的独立整数实现核对结果长度和 SHA-256，包含位图行尾填充，并校验 CLI 收据、运行中应用的 ELF 摘要、样本数量和每组预期命中范围。生产性能取无插桩的 A/B 数据。CSV 给出单轮和合并样本的中位数与最近秩 P95、同组两轮漂移和相对 A 的耗时降幅。负数代表退化，解读收益时还需检查漂移和尾延迟。

长测对六种操作各重复 1,000 次。相机测试在每次 QQVGA 采集前、采集中和采集结束后对比 RGB565 对齐与偏移加法。对比各次 `S3SOAK`、`S3STOP` 的堆快照以排查持续变化。相机 CSV 同一周期的各阶段共用关停后快照。各个堆的历史最低值可能出现在不同时刻，其总和仅为下界。

JPEG 使用相同的 QVGA RGB565 合成源，质量 40，4:2:0 采样。编码及 40×30 灰度解码均测两种复制模式。全尺寸解码写回压缩缓冲区时必须拒绝越界扩容。主机跨轮比较码流及解码结果摘要，验证可重复性和分配成本。画质需单独评估。全尺寸解码对照自动 GC 和每 16 次显式回收。`call` 为 API 耗时，`path` 加上恢复输入、创建图像和显式回收，`observed_drain` 包含带检查的完整循环与最后一次回收。空闲内存突增只提供相关性线索，不能据此断言停顿的原因。保留逐次记录和堆快照供进一步分析。

## 看门狗回放

在 S3 默认 UART 控制台启用的配置下，为诊断插桩命令添加 `--uart`。用独立只接收链路单独采集 UART0，同时保留 EV-MUX 输出。在 device.py 末追加 `run(markers=True, budget_ms=230000)`，保存完整双路日志及对应固件 ELF。用 `python replay.py firmware.elf uart.log` 检查最后标记与复位证据。138 项应有连续 414 个标记，每项分别在回收和测量前、序列化前及输出后发出。最后标记只能定位阶段，故障归因还需核对对应 S3AB、S3END 失败数和异常栈。

## 固定地址长尾复测

在无插桩固件追加 `run(n=300, fixed=True, budget_ms=230000)`。两个 7×1 和两个 RGB565 偏移 2 字节用例复用同一块内存。运行 `python fixed_report.py A1.log B1.log B2.log A2.log` 核对地址、主频、样本数和参考字节。每行输出用例、ELF 摘要、源和操作数地址、冷调用耗时、P50 和 P95（微秒）。另核对构建来源，保留完整诊断轮次的后端计数。

## S3 DevKitC UVC

将构建命令中的板型替换为 `ESP32_S3_DEVKITC_UVC`。A、B、D 均保留 32 KiB 指令缓存和启用 PSRAM 时的 112 KiB 初始堆。另测原版默认配置时单列结果，避免把缓存和分配策略的影响归为 CP3 加速。

通过 UART0 连接 EV-MUX，原生 USB 引脚以主机模式连接摄像头。此接线不运行独立 UART 标记固件。逐轮保留固件身份、生效配置和板型。仅在已接入 ST7789 时执行写屏测试。

在两版无插桩固件上单独运行 `allocation.py`，先检查 7×1 位图标量回退，再使用 160×48 灰度输入比较复用 RGB565 输出和独立复制。S3ALLOC 各列依次为操作、自动 GC 开关、样本数、P50、P95 和最大耗时，时间单位为微秒。短批次每 12 次调用前显式回收一次。最后的 `rgb.continuous` 开启自动 GC，连续复制 600 次，期间不手动回收。脚本结束时恢复原有 GC 开关。还需要保留完整的 138 项顺序测试，独立分批会改变分配顺序，可能掩盖连续回收。
