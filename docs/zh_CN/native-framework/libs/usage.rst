C API 与资源所有权
===================

:link_to_translation:`en:[English]`

函数声明和功能开关见 :doc:`reference`。引入 ``esp_vision_libs.h`` 可使用当前构建配置启用的操作族，也可以引入专用公共头。Context 头包含共享值类型。

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - 资源或描述符
     - 所有权与生命周期
   * - ``esp_vision_libs_context_t``
     - 调用 ``context_create`` 前将输出句柄设为 NULL。初始化失败时保留原句柄。Context 持有工作区和计入预算的分配。释放全部子资源后，向 ``context_destroy`` 传入句柄地址。成功时清空句柄，失败时保留句柄。
   * - ``esp_vision_libs_image_view_t``
     - 在调用期间借用只读像素，包含有效字节数、宽高、行步幅及像素格式。宽高范围为 1–32767。GRAY1 以 32 位字打包每行。
   * - ``esp_vision_libs_image_buffer_t``
     - 借用调用者持有的可写存储，显式记录容量与布局。
   * - 结果缓冲区描述符
     - 调用者持有结果记录和负载数组。``capacity``、``count`` 和 ``required_count`` 分别表示元素容量、已发布数量及所需数量。带 ``_bytes`` 的字段以字节为单位。字节负载用偏移和长度引用，按各函数的规则解释。
   * - ``esp_vision_libs_model_t``
     - 由 context 管理。向 ``model_unload`` 传入句柄地址，成功时清空句柄，失败时保留。COPY 资源在加载时复制，BORROW 资源须保持对齐、可读且内容不变，直至卸载。FILE 资源通过应用配置的 C 文件系统读取。接口不接收文件回调。
   * - ``esp_vision_libs_tracker_t``
     - 持有模型句柄和跟踪状态。创建后用图像和 ROI 初始化，随后更新。销毁 context 前向 ``tracker_destroy`` 传入句柄地址，成功时清空句柄，失败时保留。

``esp_vision_libs_image_buffer_as_view`` 直接借用现有存储，无需复制像素或分配内存。传入实际已初始化且可访问的字节跨度，覆盖各行实际访问的字节并且不超过容量。视图保留指针、尺寸、格式与步幅，并记录这段字节跨度。失败时保留输出描述符。读者使用视图期间，持有者须保证像素存活且内容不变。所有读取结束后，具有写权限的调用方可再次写入。均值滤波、ESPDet 推理和原图坐标绘制流程见 :download:`C++ 推理示例 <../../../../components/esp_vision_libs/examples/model_inference/README.zh_CN.md>`。

``esp_vision_libs/task/results.h`` 中的任务结果类型可独立于推理后端引入。使用构建能力宏检查任务是否启用。

图像、推理与跟踪均为同步调用。计算及资源修改在 context 已占用时返回 ``BUSY``。只读模型元数据查询由调用方与卸载操作同步。imlib 和 ZXing 还有后端共享的互斥保护，不同 context 的操作也可能返回 ``BUSY``。Blob 回调在 context 和 imlib 保护期间执行，视图在回调返回时失效，调用方需避免重入。

加载模型和创建 tracker 前，将输出句柄设为 NULL。创建失败时保留句柄。

模型配置
--------

``esp_vision_libs_model_config_t`` 有四个字段，由原始推理和类型化任务共用。

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - 字段
     - 用途
   * - ``backend``
     - 选择 ``ESP_VISION_LIBS_ESPDL`` 或 ``ESP_VISION_LIBS_TFLITE``，并启用对应的构建选项。
   * - ``weights``
     - 以 FILE、MEMORY_COPY 或 MEMORY_BORROW 提供一个模型资源。
   * - ``labels``
     - 可选标签资源描述符指针，也可传入 NULL。OCR 字典通过独立入口提供。
   * - ``arena_limit_bytes``
     - 模型 arena 上限。外部后端的其他分配可能超出该统计口径。

旧的 ``family``、``assets`` 和 ``asset_count`` 字段已移除。检测、分类、姿态和 OCR 通过调用方持有的任务配置选择任务类型和预处理，配置传给对应的校验和运行接口。加载模型仅创建模型句柄。NanoTrack 使用有状态的跟踪配置，分别提供 template、search 和 head 模型资源。

FILE 路径须通过应用的 C 文件系统读取，由应用负责挂载。COPY 在加载时复制数据。BORROW 的字节存储由调用者保活至卸载，期间须保持对齐、可读且内容不变。所有资源描述符都只借用至加载调用返回，借用的字节存储仍遵循其自身的生命周期。

调用顺序
--------

- 图像操作依次调用 ``esp_vision_libs_context_create``、所需图像或 codec 接口和 ``esp_vision_libs_context_destroy``。
- 模型推理依次调用 ``esp_vision_libs_model_load``、元数据查询、``model_run``、``model_run_image`` 或类型化任务接口，最后调用 ``esp_vision_libs_model_unload``。
- 分类先按模型校验调用方持有的分类配置，再将配置和单次调用选项传给 ``esp_vision_libs_classifier_run``。
- 检测、姿态和 OCR 先加载模型、校验对应的任务配置，再用调用者持有的结果缓冲区执行。每次调用借用任务配置至返回。
- 跟踪在配置中选择 ``ESP_VISION_LIBS_TRACKER_NANOTRACK``，依次调用 ``esp_vision_libs_tracker_create``、``tracker_init``、重复调用 ``tracker_update``，最后调用 ``tracker_destroy``。也可将 ``template_model`` 设为空 MEMORY_BORROW（路径和数据为 NULL，字节数为零），在每次初始化时调用 ``esp_vision_libs_tracker_init_with_template`` 并提供模板。普通 ``tracker_init`` 要求已配置模板。按次提供的资源及描述符只借用至返回，源数据在调用期间保持不变，临时模型在返回前释放，仅保留目标特征。COPY、BORROW 和 FILE 配置沿用原有存活规则。参数校验或模型加载失败保留上次目标，后端执行失败可能使 tracker 进入 FAILED。

张量名称、维度、量化数组、标签和性能剖析字符串为借用元数据，在卸载时失效。同步推理期间维度保持稳定，包括后端临时调整形状时。原始推理按原始类型向调用方缓冲区复制字节。公开模型状态为 READY 或 FAILED，失败句柄需要卸载。Tracker 状态为 CREATED、INITIALIZED 或 FAILED，初始化成功后才能更新。

``model_run_image`` 每次调用接收显式预处理配置，配置只借用至返回。普通预处理按 ``(sample-mean)/std`` 处理采样值后量化，要求 mean/std 有限且 std 非零。可选映射记录缩放、填充和坐标转换，仅在成功时写入。

.. list-table::
   :header-rows: 1
   :widths: 20 38 42

   * - 任务
     - 配置
     - 入口
   * - 分类
     - ``esp_vision_libs_classifier_config_t``
     - ``esp_vision_libs_classifier_validate``、``esp_vision_libs_classifier_run``
   * - 检测
     - ``esp_vision_libs_detector_config_t``
     - ``esp_vision_libs_detector_validate``、``esp_vision_libs_detector_run``
   * - 姿态
     - ``esp_vision_libs_pose_task_config_t``
     - ``esp_vision_libs_pose_task_validate``、``esp_vision_libs_pose_task_run``
   * - OCR 区域
     - ``esp_vision_libs_ocr_detector_config_t``
     - ``esp_vision_libs_ocr_detector_validate``、``esp_vision_libs_ocr_detector_run``
   * - OCR 文本
     - ``esp_vision_libs_ocr_recognizer_config_t``
     - ``esp_vision_libs_ocr_recognizer_validate``、``esp_vision_libs_ocr_recognizer_run``
   * - OCR 原始张量
     - ``esp_vision_libs_ocr_recognizer_raw_config_t``
     - ``esp_vision_libs_ocr_recognizer_run_raw``

ESPDET 使用最近邻预处理时，先创建 PSRAM 工作区为空的独占上下文，再加载模型，并在检测前调用一次 ``esp_vision_libs_espdet_prepare_workspace()``。预留归上下文所有，受其内存预算和回退策略约束。预留上限为 1 MiB，自定义模型可能需要调用方配置更大的工作区。只校验模型时使用 ``esp_vision_libs_detector_validate()``。

``find_*_with_allocator()`` 系列几何、AprilTag、二维码及条码函数只检测一次，确定结果数量和字节数后再请求空间。传入零初始化的结果描述符和同步分配回调。两份缓冲在调用返回前均须有效，部分分配也由调用方负责。回调不得重入上下文或跨 Libs 栈展开。容量不足时只报告所需空间。需要旧版检测结果时可选择旧轴向角度、轴向梯度或严格角点峰值规则。固定缓冲入口行为保持不变。

OCR 文本识别通过任务配置借用字典字节，原始张量识别无需字典。模型标签单独通过 ``model_load`` 提供。调用方持有结果数组、文本和原始张量缓冲区。在卸载之前，复制仍需使用的借用元数据。

向 ``esp_vision_libs_model_unload`` 传入 ``&model``，向 ``esp_vision_libs_tracker_destroy`` 传入 ``&tracker``。成功时清空句柄，失败时保留句柄供重试。释放子资源后再销毁 context。

模型输入或输出数量错误、输入字节数错误、可检测的输出重叠及 context 忙时保留张量描述符。准入后的容量不足会在执行前发布所需字节数，其他执行错误清空长度。

ESP-DL 的 RGB565_LE 双线性预处理在无 letterbox、三通道 INT8 且采用逐张量二的幂量化时，可以使用临时 context 工作区缓存列坐标与权重。其他配置或工作区不足时使用通用路径，保持相同的采样、舍入和输出张量合同。

显式 ROI 必须在图像范围内，支持 NULL 的接口将其视为整图。除支持完全同布局原地操作外，输入与输出不得重叠。零容量目标仍需有效的尺寸、步幅与格式。嵌套数组与描述符按自然对齐。滤波邻域边长为 ``2*radius+1``，卷积系数个数等于其面积。可选颜色或 alpha 查找表均为 256 项。容量错误发布零结果及已知需求，未知需求为零。含回调的调用遇到容量错误后，由调用者判断是否重跑。

``image_colorize`` 在调用期间借用对齐且不可修改的 256 项 RGB565 调色板。GRAY1 使用索引 0 和 255，GRAY8 使用像素值作为索引。调色板与输出不能重叠。旧内置调色板标识及 ``map`` 字段已移除。

ZXing 解码 Code 128、EAN/UPC 返回 UTF-8 HRI 字节范围，结尾不追加 NUL。QR 负载可含 NUL。条码枚举还包含其他值，实际支持范围以上述格式为准。

PNG 解码要求 ``png_background_set`` 和显式 RGB 背景，透明度及透明键在编码采样空间合成，输出为 GRAY8 或 RGB565_LE。APNG 只解默认 IDAT 图像。失败后图像不可用，可能存在部分写入。可选 PNG 解码使用 context 互斥保护，分配由 context 统计，独立于 imlib 的后端互斥锁。

阈值列表
--------

当 ROI 和 mask 为 NULL，且 ``zero`` 关闭时，``esp_vision_libs_image_binary`` 可以直接将整帧 GRAY8 或 RGB565_LE 打包为 GRAY1，无需工作区。输出可使用独立可写缓冲，也可与源使用同一基址，此时目标步长不得超过源步长。两个描述符均需提供各自完整的字节范围。同址打包后使用目标描述符访问结果，原先的源视图失效。函数只写入有效像素位。

``esp_vision_libs_threshold_t`` 使用包含端点的区间。GRAY1 的 L 取 0–1，GRAY8 取 0–255，RGB565 LAB 的 L 取 0–100，A/B 取 −128–127。灰度未使用通道为零。唯一允许的逆序区间是 ``low={1,0,0}, high={0,0,0}``，用于表示空谓词。其他逆序或超出值域的区间无效。

ESP32-P4 与双核 ESP32-S31 的 GNU ESP-IDF 构建可独立启用 ``CONFIG_ESP_VISION_LIBS_MEDIAN_PIE`` 和 ``CONFIG_ESP_VISION_LIBS_MORPHOLOGY_PIE``，两项均默认关闭。3×3 内核处理已对齐的内部区域，邻接向量只加载行内有效像素。GRAY8 中值支持所有非零排序等级，保留 64 桶量化，适用于无阈值后处理的调用。GRAY8 和 RGB565 形态学覆盖腐蚀、膨胀的全部合法阈值，以及开、闭、顶帽和黑帽中的对应行计算。有掩码时，只有连续选中的区域可走 PIE。图像边缘、过短或未对齐的区域、其他参数和不符合条件的任务使用 C 路径。ESP32-S31 需要把任务绑定至 CPU1。可原地处理的调用复用现有行工作区并保留行填充。

二值化、直方图/统计和回归的列表长度由数组大小校验及 context 资源限制。直方图/统计与回归会在进入后端前拒绝各谓词的最坏采样贡献之和超过 ``INT_MAX`` 的请求。Blob 的 ``threshold_code`` 每项占一位，最多 32 项。各谓词匹配后与 ``invert`` 异或，空谓词反相后匹配所有像素。保留顺序和空槽，每个槽位保留其在 ``blob.code`` 中的位，直方图和回归逐项累加贡献。``count=0`` 时，二值化无匹配，Blob 和回归无有效结果，直方图跳过阈值筛选。反相不改变这些空列表行为。

资源上限
--------

``esp_vision_libs_context_config_t`` 分别设置内部 RAM 和 PSRAM 的工作区、持久分配及峰值上限。启用 ``allow_psram_fallback_to_internal`` 后，PSRAM 无法满足的分配请求可回退到内部 RAM，仍受内部 RAM 预算约束。零限额禁止相应分配。``esp_vision_libs_context_get_memory_info`` 报告已计入的分配、峰值、工作区用量、模型 arena 及借用资源。调用者像素和借用模型权重归调用方持有。ESP-DL 或 ZXing 外部分配可能使 ``accounting_complete`` 为 false。Context 预算仅约束可计入的分配，后端的分配失败按其自身合同处理。

TFLite 在 ``arena_limit_bytes`` 内探测需求，保留测得的 arena 加不超过 1024 字节余量。``arena_bytes`` 报告保留量。探测临时分配计入 context 峰值。

NanoTrack 的 ``arena_limit_bytes`` 覆盖常驻的 search、head arena 和初始化期间的临时 template arena。多个模型共用预算时，调用方可通过 ``esp_vision_libs_tracker_init_with_template_limit()`` 进一步限制该次初始化使用的 template arena。

CPU 图像临时空间使用配置的工作区。仅在预留内部工作区时优先选用它，只预留 PSRAM 工作区也有效。工作区耗尽时返回错误。

填充矩形和带掩码清屏直接写入调用者持有的 GRAY1、GRAY8 或 RGB565_LE 画布，兼容带行填充或未对齐的缓冲区，无需工作区，并保留填充。矩形边框也可直接写入紧凑、偶数宽且起始地址四字节对齐的 RGB565_LE 画布。其余边框布局使用暂存并保留行尾填充。兼容布局的直方图输入、差分图和滤波遮罩可以在调用期间只读借用。邻域滤波按修改像素保留算法所需工作区。

创建 context 前可用 ``esp_vision_libs_draw_rectangle_workspace()`` 查询矩形的工作区。该查询覆盖边框操作。直接绘制的边框返回零，暂存绘制的边框返回计入最坏对齐的上限。填充矩形在所有支持的布局中均无需工作区。上述条件适用于空工作区和调用者持有的像素。

``esp_vision_libs_image_mask_workspace()`` 可查询矩形、圆形和椭圆形遮罩操作在空工作区中的所需容量。上界包含紧排的单比特遮罩，无法借用画布时还包含暂存画布。目标像素由调用方持有，存储须独立于上下文。

``esp_vision_libs_image_gaussian_workspace()`` 可查询系数可用 Q16 表示的无掩码 3×3 GRAY8 Gaussian，以及带或不带掩码的 5×5 GRAY8 Gaussian 所需工作区。返回值已计入对齐开销，可用于空 context 的任一工作区内存池。半径二的 GRAY8 Gaussian 和均值滤波直接读取各自步幅的图像行，支持 ROI 和掩码。原位调用使用三行工作区，独立目标无需行工作区。查询返回 ``ESP_VISION_LIBS_UNSUPPORTED`` 时，其他 Gaussian 配置仍可使用常规工作区调用。

GRAY8 Canny 可用 ``esp_vision_libs_image_canny_workspace()`` 查询源图和 ROI 所需的工作区，返回值已计入对齐开销。滤波复用调用者的源和目标像素及三行梯度工作区。目标整幅图先做高斯平滑，随后在 ROI 内写入边缘结果，行填充保持原值。支持原位操作。

符合条件的 3×3 GRAY8 均值、中值、众数、中点、腐蚀和膨胀使用 ``esp_vision_libs_image_gray3_workspace()`` 返回的两行容量，支持有掩码和无掩码调用。单遍操作使用独立目标时无需行工作区。GRAY1 排序滤波以及 GRAY1 和 RGB565 形态学也使用紧排行工作区，Python 调用适用同样的规则。开运算和闭运算需要三行。GRAY8 和 RGB565 帽运算需要四行，GRAY1 帽运算需要三行。

RGB565 半径为 1 的均值滤波可用 ``esp_vision_libs_image_rgb565_mean3_workspace()`` 查询原地处理所需的两行工作区。使用 ROI 或掩码时仍按完整图宽计算。独立且不重叠的目标无需行工作区。

使用 ``esp_vision_libs_image_filter_workspace()`` 查询全图原位的全局直方图均衡、均值、阶次滤波、卷积、高斯、拉普拉斯、双边和形态学操作所需的空工作区容量。查询考虑源图和掩码布局、核半径及对齐，必要时计入暂存像素。直方图查询 ``esp_vision_libs_image_histogram_workspace()`` 考虑桶数、图像布局和可选差分图。直方图输出数组和阈值处理使用独立存储。

``esp_vision_libs_match_template_workspace()`` 返回基于列统计的穷举模板匹配工作区大小，符合直接路径条件的菱形搜索返回零。两种搜索都需要有效的 context。直接算术可传入空 context。格式、几何或选项需要通用工作区时，直通调用返回 ``ESP_VISION_LIBS_UNSUPPORTED``。

ESP32-P4 和 ESP32-S31 可通过 ``CONFIG_ESP_VISION_LIBS_PPA_FILL`` 启用可选的 PPA 填充。符合条件的 Libs 无掩码清屏和实心矩形直接写入紧排、对齐的 GRAY8 或 RGB565 PSRAM 缓冲区。从相机初始化到确认关停，相机保留硬件优先权，此时绘制沿用软件路径。试验阶段每次填充至少覆盖 64 KiB 的像素。 ESP-IDF 客户端由 Libs 共享，在 context 之外分配。进入硬件路径时，该 context 会标记内存统计不完整。

``CONFIG_ESP_VISION_LIBS_PPA_SRM`` 为符合条件的单位倍率裁剪、镜像和直角变换启用 PPA，源和目标分别使用同格式的紧排、对齐 GRAY8 或 RGB565 PSRAM 图像。启用 Flash 加密时走软件路径。PPA 重采样的结果可能与最近邻插值不同，因此非单位倍率缩放仍由软件执行。``CONFIG_ESP_VISION_LIBS_PPA_BLEND`` 为符合条件的 RGB565 不透明、无掩码绘制启用 PPA，源和目标使用独立的 PSRAM 图像。两者至少处理 64 KiB 的目标像素，并与 Fill 共用相机优先机制。硬件操作在同步传输和缓存同步完成后返回。

``esp_vision_libs_draw_image()`` 可将同格式的 GRAY8 或 RGB565 源图像直接合成到调用方的目标行。此路径适用于显式 1:1 绘制，且不用居中、镜像、转置、通道提取或调色板。支持裁剪、源 ROI、固定 alpha、目标掩码和带填充或未对齐的图像行。传入 NULL context 可请求无工作区路径。配置需要 context 时，函数在写入目标前返回 ``ESP_VISION_LIBS_UNSUPPORTED``，调用方可用有效 context 重试。ESP32-P4 和 ESP32-S31 可选择启用 PIE，让符合运行条件的任务把至少 64 像素的对齐 GRAY8 区段与目标原像素混合。

当颜色和透明度调色板各有 256 项时，显式最近邻绘制可将 GRAY8 索引图直接合成到 RGB565_LE 目标行。支持源 ROI、裁剪、镜像、全局透明度、黑色背景和带填充的行。传入有效的 context，将 ``rgb_channel`` 设为 -1，并关闭掩码、居中、转置、先提取通道和先应用调色板。该路径的工作区查询返回零，合并透明度权重使用 256 字节的栈上查找表。

其他符合条件的显式最近邻或双线性绘制中，GRAY8 带调色板绘制到 RGB565，以及 RGB565 无调色板绘制到 GRAY8，可只暂存受影响的目标行。``esp_vision_libs_draw_image_workspace()`` 返回适用配置所需的充分容量，含对齐开销和源图暂存。容量为零时仍可能需要有效上下文。其他配置的查询可返回 ``ESP_VISION_LIBS_UNSUPPORTED``，绘制仍使用原有后端。

其他原生 RGB565 绘制在关闭 GPU、未使用掩码、转置、调色板或通道提取，并且源与目标互不重叠、紧凑、偶数宽、四字节对齐时，可以借用两端缓冲。行工作区在首次写入前分配。其他布局和变换保留暂存路径，RGB565 暂存路径按行写回，保留目标行填充。

``esp_vision_libs_jpeg_encode_into()`` 将紧凑 GRAY8 或自然对齐的 RGB565 编码到固定的调用方缓冲区，无需 context 或分配。质量范围 1–100，容量不超过 ``INT_MAX``，输出描述符、输出存储、输入描述符与输入像素不得交叠。参数校验失败保留长度。后续失败将长度置零，可能写入部分数据。容量不足返回 ``BUFFER_TOO_SMALL``，需要所需大小时请使用 ``esp_vision_libs_image_encode()``。``esp_vision_libs_jpeg_validate()`` 检查受支持的 8 位 Huffman JPEG 结构和表，不解码熵数据。宽高要求 1–65535 并与 SOF0/1/2 一致，通道数 1–4 且以 EOI 结束。通过仅表示结构检查成功，未通过也可能是格式有效但不受支持的 JPEG。

在已启用 PSRAM 且未启用 Flash 加密的 ESP32-P4 或 ESP32-S31 编解码构建中，默认开启 ``CONFIG_ESP_VISION_LIBS_P4_JPEG_ENCODER``。调用一次 ``esp_vision_libs_jpeg_encoder_create(dma_bytes, &encoder)``，随后反复编码。句柄在 context 预算外持有 IDF 编码器和按缓存行对齐的 PSRAM。除了指定的码流容量，还要为驱动预留 1024 字节，并计入缓存行取整和编码器本身的开销。请检查创建结果。选项关闭时，创建函数返回 ``UNSUPPORTED``，句柄为 NULL。

调用 ``esp_vision_libs_jpeg_encoder_encode_into()`` 时，在原有固定缓冲区参数前传入句柄。硬件读取位于 DMA 可访问的 PSRAM 中、按 16 字节对齐的紧排 GRAY8 或 RGB565_LE 图像。宽高均须小于 16384。灰度使用完整的 8×8 块，不受色度采样选项影响。RGB565_LE 的 4:2:0 要求完整的 16×16 块，4:2:2 要求完整的 16×8 块。AUTO 在质量为 1–35 时选择 4:2:0，36–59 时选择 4:2:2，60–100 时使用软件 4:4:4。句柄为 NULL、其他合法输入、硬件出错或私有缓冲区不足时走软件路径。原有的 ``esp_vision_libs_jpeg_encode_into()`` 始终使用软件编码。

硬件码流通过结构校验后复制到调用方缓冲区，保留至 EOI。输出无需 DMA 对齐。JPEG 字节、大小和解码颜色可能与软件结果不同。调用方容量不足时返回 ``BUFFER_TOO_SMALL``，两个长度均为零。并发使用同一句柄返回 ``BUSY``。等待所有调用结束后，用 ``esp_vision_libs_jpeg_encoder_destroy(&encoder)`` 释放资源。

``esp_vision_libs_image_encode()`` 和可增长的 JPEG 编码接口可直接读取 GRAY8 和自然对齐的 RGB565 图像行，支持合法的行填充。无需像素变换时，可增长接口也直接读取这两种格式的未缩放裁剪区域。固定缓冲区接口沿用上文的紧凑布局要求。

ESP32-S3 始终使用软件解码。在启用 PSRAM 且关闭 Flash 加密的 ESP32-P4 和 ESP32-S31 上，``esp_vision_libs_image_decode()`` 默认优先使用硬件解码单次扫描的基线 JPEG。灰度输出 GRAY8，彩色输出 RGB565_LE。宽高均须小于 16384 且满足完整编码块要求。灰度和 4:4:4 为 8×8，4:2:2 为 16×8，4:2:0 为 16×16。硬解结果可能与软件逐像素不同。需要保持软件结果时，构建时设置 ``CONFIG_ESP_VISION_LIBS_HW_JPEG_DECODER=n``。

RGB565 输出按 JPEG 的全范围 YCbCr 转换。IDF 的 BT.601 预设会扩展有限范围的亮度，使全范围 JPEG 丢失暗部和高光层次。Libs 仅在自己的彩色解码任务启动传输前设置 DMA2D 转换矩阵。该实现依赖 P4（IDF 5.5 和 6.x）和 S31（IDF 6.1）的 DMA2D 接收回调注册顺序。如果回调未能设置矩阵，Libs 丢弃硬件结果并转用软件。灰度输出无需颜色转换。

硬件在现有工作区内使用 DMA 可访问且按缓存行对齐的 PSRAM。若输入不在可用的 PSRAM 中或起始地址未按 16 字节对齐，解码器会尝试用剩余工作区暂存输入。布局、采样或输出格式不兼容、工作区不足或驱动失败时，解码器回收临时空间并尝试软件解码。仅成功后才写入目标图像，保留行填充。IDF 临时驱动资源不计入 context 预算，因此尝试创建驱动后 ``accounting_complete`` 为假。

用 ``esp_vision_libs_image_probe()`` 获取图像信息后，可用 ``esp_vision_libs_image_decode_workspace()`` 查询 JPEG、已启用的 PNG，以及按探测像素格式解码的 BMP 和 PNM 所需工作区。PNG 的预留工作区为零，解码动态分配仍受 context 堆预算约束。目标像素由调用者另外提供。

调用前查询版本及能力。对于不受支持的格式或模式，已启用的接口可返回 ``ESP_VISION_LIBS_UNSUPPORTED``。见 :download:`C 图像处理示例 <../../../../components/esp_vision_libs/examples/image_processing/README.zh_CN.md>`。

能力查询返回已编译后端及任务掩码。``pixel_formats`` 表示图像操作格式的并集，IMAGE 关闭时为零。原操作名列表、模型族掩码与 ``nanotrack`` 字段已移除。调用方根据能力位和已启用的声明选择操作。

帧池、租约及异步执行由消费者或平台管理。Libs 在同步调用期间借用图像视图和缓冲区。相机、LCD、DMA 完成状态及 Python 对象生命周期由调用方管理。

结果发布
~~~~~~~~

传统特征、直方图和固定统计结果在准入出错、配置不受支持或保护锁被占用时保留输出。数组结果仅在准入成功后初始化数量，执行开始后失败则令数量为零，只有容量不足才发布已知需求。固定统计、回归、模板和眼睛定位在执行与工作区清理均成功后发布。模型性能剖析失败时保留固定摘要，仅在容量不足时发布所需模块数。像素目标及直接 JPEG 接口服从上述各自的失败合同。
