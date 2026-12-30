C API and resource ownership
============================

:link_to_translation:`zh_CN:[中文]`

Use :doc:`reference` for declarations and operation availability. Include ``esp_vision_libs.h`` for the configured families or select dedicated public headers. The context header includes the shared types.

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Resource or descriptor
     - Ownership and lifetime
   * - ``esp_vision_libs_context_t``
     - Initialize the handle to NULL before ``context_create``; failure preserves it. The context owns workspace and charged allocations. After all children have been released, pass the address of the handle to ``context_destroy``. Success clears it; failure leaves it unchanged.
   * - ``esp_vision_libs_image_view_t``
     - Borrows immutable pixels for the call; explicitly records byte size, width, height, row stride and pixel format. Width and height are 1–32767. GRAY1 rows are packed in 32-bit words.
   * - ``esp_vision_libs_image_buffer_t``
     - Borrows caller-owned writable storage with an explicit capacity and layout.
   * - Result buffer descriptors
     - The caller owns records and payload arrays. ``capacity``, ``count`` and ``required_count`` distinguish available, written and required elements. Fields ending in ``_bytes`` are measured in bytes. Byte payloads have offset/length references, not implicit C strings.
   * - ``esp_vision_libs_model_t``
     - Owned by its context; pass its address to ``model_unload``. Success clears the handle and failure preserves it. COPY assets are copied; BORROW assets must remain aligned, readable and unchanged until unload. FILE assets are read through the configured C filesystem; the API does not accept file callbacks.
   * - ``esp_vision_libs_tracker_t``
     - Owns model handles and tracking state. Create, initialize with an image/ROI, update, then pass its address to ``tracker_destroy`` before destroying the context. Success clears the handle and failure preserves it.

``esp_vision_libs_image_buffer_as_view`` borrows the buffer's existing storage with no pixel copy or allocation. Pass the actual initialized and accessible byte span, not merely the storage capacity; it must include the addressed bytes in every row and may not exceed capacity. The returned view keeps the pointer, dimensions, format and stride and records exactly that span. Failure leaves the output descriptor unchanged. The owner must keep the pixels alive and immutable while readers use the view; write only after readers finish and the caller has write permission. For a complete mean-filter, ESPDet inference and source-coordinate rectangle example, see :download:`model_inference <../../../../components/esp_vision_libs/examples/model_inference/README.md>`.

The task result types in ``esp_vision_libs/task/results.h`` can be included independently of the inference backends. Use the build capability macros to check whether a task is enabled.

Image, inference and tracking operations are synchronous. Computation and resource mutation return ``BUSY`` when their context is in use. Read-only model metadata queries do not acquire that guard; synchronize them with model unload. imlib and ZXing also use separate backend-wide guards, so operations on distinct contexts can return ``BUSY``. Blob callbacks run under the context and imlib guards and their views expire when the callback returns. Avoid reentering a protected operation from the callback.

Initialize model and tracker output handles to NULL before loading or creating them. Creation failures leave those handles unchanged.

Model configuration
-------------------

``esp_vision_libs_model_config_t`` has four fields, used by both raw inference and typed tasks:

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - Field
     - Purpose
   * - ``backend``
     - Select ``ESP_VISION_LIBS_ESPDL`` or ``ESP_VISION_LIBS_TFLITE``; enable the corresponding build option.
   * - ``weights``
     - Supply one model asset as FILE, MEMORY_COPY or MEMORY_BORROW.
   * - ``labels``
     - Supply an optional pointer to a label asset descriptor, or NULL. Labels are separate from an OCR dictionary.
   * - ``arena_limit_bytes``
     - Set the model arena limit; this does not account for every allocation made by an external backend.

The former ``family``, ``assets`` and ``asset_count`` fields have been removed. Detection, classification, pose and OCR select their task profile and preprocessing through caller-owned task configurations passed to their validate/run APIs. Loading a model does not create a task object or select a task family. NanoTrack has its own stateful tracker configuration with separate template, search and head model assets.

FILE paths must be readable through the application's C filesystem; Libs does not mount storage. COPY assets are copied during loading. BORROW storage remains the caller's responsibility until unload, including alignment and immutability. In all cases the source descriptor itself is borrowed for the load call; it is not a substitute for keeping borrowed bytes alive.

Call sequences
--------------

- Image operations: ``esp_vision_libs_context_create`` → image/filter/draw/feature/codec API → ``esp_vision_libs_context_destroy``.
- Models: ``esp_vision_libs_model_load`` → metadata queries → ``model_run``, ``model_run_image`` or typed detection/classification/pose/OCR APIs → ``esp_vision_libs_model_unload``.
- Classification: validate a caller-owned classifier configuration against a model, then pass it with per-call options to ``esp_vision_libs_classifier_run``. The configuration remains caller-owned.
- Detection, pose and OCR: load the model, validate the corresponding task configuration, then run it with caller-owned result buffers. Task configurations are borrowed for each call; they are not persistent task handles.
- Tracking: choose ``ESP_VISION_LIBS_TRACKER_NANOTRACK`` in the configuration, then call ``esp_vision_libs_tracker_create`` → ``tracker_init`` → repeated ``tracker_update`` → ``tracker_destroy``. Alternatively set ``template_model`` to empty MEMORY_BORROW (NULL path/data, zero bytes), then use ``esp_vision_libs_tracker_init_with_template`` with an explicit template asset on each initialization; ordinary ``tracker_init`` requires a configured template. The new initializer borrows the descriptor and asset only until return, frees its temporary model before returning, and keeps only target features. Existing COPY/BORROW/FILE configurations retain their original lifetime rules. Source storage must stay immutable during the synchronous call; a failed model/argument initialization preserves the previous target, while a backend execution failure may mark the tracker FAILED.

Tensor names, dimensions, quantization arrays, labels and profile strings returned by metadata APIs are borrowed from the handle and expire at unload. Tensor dimensions remain stable across synchronous runs, including temporary backend reshaping. Raw inference copies tensor bytes into caller-owned output buffers without implicit dequantization. The public model state is READY or FAILED; a failed handle must be unloaded. Trackers distinguish CREATED, INITIALIZED and FAILED; updates require successful initialization. There is no asynchronous control state.

``model_run_image`` takes an explicit preprocessing configuration for each call and can return the resulting resize, padding and coordinate mapping. The configuration is borrowed for the call; the optional mapping is written only on success. Normal preprocessing applies ``(sample-mean)/std`` before quantization and requires finite mean and std values and nonzero std.

.. list-table::
   :header-rows: 1
   :widths: 20 38 42

   * - Task
     - Configuration
     - Entry points
   * - Classification
     - ``esp_vision_libs_classifier_config_t``
     - ``esp_vision_libs_classifier_validate``, ``esp_vision_libs_classifier_run``
   * - Detection
     - ``esp_vision_libs_detector_config_t``
     - ``esp_vision_libs_detector_validate``, ``esp_vision_libs_detector_run``
   * - Pose
     - ``esp_vision_libs_pose_task_config_t``
     - ``esp_vision_libs_pose_task_validate``, ``esp_vision_libs_pose_task_run``
   * - OCR regions
     - ``esp_vision_libs_ocr_detector_config_t``
     - ``esp_vision_libs_ocr_detector_validate``, ``esp_vision_libs_ocr_detector_run``
   * - OCR text
     - ``esp_vision_libs_ocr_recognizer_config_t``
     - ``esp_vision_libs_ocr_recognizer_validate``, ``esp_vision_libs_ocr_recognizer_run``
   * - OCR raw tensors
     - ``esp_vision_libs_ocr_recognizer_raw_config_t``
     - ``esp_vision_libs_ocr_recognizer_run_raw``

For ESPDET with nearest-neighbor preprocessing, create a dedicated context with an empty PSRAM workspace slot, load the model, and call ``esp_vision_libs_espdet_prepare_workspace()`` once before detection. The context keeps the reservation and applies its memory limits and fallback policy. The reservation is capped at 1 MiB. Custom models may need a larger caller-configured workspace. Use ``esp_vision_libs_detector_validate()`` for validation without reservation.

The ``find_*_with_allocator()`` geometry, AprilTag, QR and barcode functions detect once and request result storage only after the required count and byte sizes are known. Pass zero-initialized result descriptors and a synchronous allocator. Keep both returned buffers live through the call. The allocator owns any partial allocation and must not reenter the context or unwind through Libs. On insufficient capacity the descriptors report required sizes without publishing any results. Select legacy axis angles, axis gradients or strict corner peaks only when matching legacy results is required. The fixed-buffer functions retain their existing behavior.

OCR text recognition borrows a dictionary byte view in its task configuration; the raw recognizer does not require a dictionary. An OCR dictionary is not a label asset passed to ``model_load``. Result arrays, text storage and raw tensor output buffers belong to the caller. Copy any borrowed metadata needed after model unload before releasing the handle.

Pass ``&model`` to ``esp_vision_libs_model_unload`` and ``&tracker`` to ``esp_vision_libs_tracker_destroy``. A successful call clears that handle; a failed call preserves it, so the caller retains responsibility for retrying cleanup. Destroy the context only after all child handles are released.

Model input and output count errors, input size errors, detectable output overlap and a busy context leave tensor output descriptors unchanged. After admission, insufficient capacity reports the required byte count without executing the model; other execution failures clear the reported lengths.

ESP-DL image preprocessing can reuse column coordinates and weights for RGB565_LE bilinear resize without letterboxing into a three-channel INT8 model input with per-tensor power-of-two quantization. The column table uses temporary context workspace. Settings outside the optimized range and insufficient temporary space use the general preprocessing path, with the same sampling, rounding and output tensor contract.

A NULL ROI means the whole image where allowed; explicit ROIs must fit within the image. Input/output overlap is rejected except for operations supporting the exact in-place layout. Zero-capacity destinations still require a valid size, stride and format. Use natural alignment for nested arrays and descriptors. Filter neighborhoods have a side length of ``2*radius+1`` and a convolution uses one coefficient per position. Optional color and alpha tables have 256 entries. Capacity errors publish zero results and report a required size when known; an unknown requirement is zero. Do not automatically replay calls with callbacks after a capacity error.

``image_colorize`` borrows an aligned, immutable 256-entry RGB565 palette for the duration of the call. GRAY1 selects entries 0 and 255; GRAY8 selects the entry matching its value. The palette must not overlap the output. The former built-in map identifiers and ``map`` field have been removed.

The ZXing barcode reader enables Code 128 and EAN/UPC and returns HRI UTF-8 text as a byte range without an added NUL terminator. The QR reader returns its decoded payload as bytes, which can contain NUL. Other values in the barcode type enum do not by themselves indicate support.

PNG decoding requires ``png_background_set`` and an explicit RGB background, even for opaque images. Alpha and transparency keys are composited in encoded sample space; the result is GRAY8 or RGB565_LE. APNG returns only the default IDAT image. Any decode failure makes the output image unusable, and a failure after decoding begins may leave partial writes. The optional PNG decoder uses the context guard and context-accounted allocations; it does not take the imlib guard.

Threshold lists
---------------

Full-frame ``esp_vision_libs_image_binary`` can pack GRAY8 or RGB565_LE directly into GRAY1 without workspace when ROI and mask are NULL and ``zero`` is disabled. Supply an independent writable output, or use the same base address with a destination stride no larger than the source stride. Both descriptors need their full byte spans. After same-base packing, the output descriptor describes the pixels and the old source view is stale. Only valid pixel bits are written.

``esp_vision_libs_threshold_t`` uses inclusive source-format intervals: GRAY1 L=0..1, GRAY8 L=0..255, and RGB565 LAB L=0..100, A/B=-128..127. Unused grayscale channels are zero. The sole accepted reversed interval is ``low={1,0,0}, high={0,0,0}``, an empty predicate. Other reversed or out-of-domain intervals are invalid.

GNU ESP-IDF builds for ESP32-P4 and dual-core ESP32-S31 can opt in separately with ``CONFIG_ESP_VISION_LIBS_MEDIAN_PIE`` and ``CONFIG_ESP_VISION_LIBS_MORPHOLOGY_PIE``. Both options default to off. The 3×3 kernels process aligned interior spans and keep adjacent vector loads within the active pixels. GRAY8 median handles all nonzero ranks with the existing 64-bin quantization and no threshold post-processing. GRAY8 and RGB565 morphology handle erosion and dilation for every legal cutoff, including passes in open, close, top hat and black hat. With a mask, only contiguous selected spans can use PIE. Borders, short or unaligned spans, other parameters and ineligible tasks use the C path. ESP32-S31 requires a task pinned to CPU1. Compatible in-place calls reuse the existing row workspace and preserve row padding.

Binary, histogram/statistics and regression accept caller-owned lists without a fixed 32-item limit, subject to checked array sizes and context resources. Histogram/statistics and regression reject requests whose worst-case sampled-pixel contributions across all predicates exceed ``INT_MAX``, before entering the backend. Blobs accept at most 32 items because ``threshold_code`` contains one bit per slot. Each predicate is matched and then XORed with ``invert``; an empty predicate matches everything when inverted. Preserve list order and empty slots: each slot retains its ``blob.code`` bit, and histogram/regression accumulate contributions per item. ``count=0`` is different: binary matches nothing, blobs/regression produce no valid result, and histogram applies no threshold filter. ``invert`` does not change those empty-list rules.

Resource limits
---------------

``esp_vision_libs_context_config_t`` sets workspace reservations and persistent/peak limits separately for internal RAM and PSRAM. The ``allow_psram_fallback_to_internal`` setting allows a PSRAM request that cannot be satisfied there to fall back to internal RAM, subject to the internal RAM budget. A zero limit authorizes zero bytes. ``esp_vision_libs_context_get_memory_info`` reports current/peak ownership, workspace high-water marks, model arena bytes and borrowed assets. Caller-owned frames and borrowed weights are not library-owned memory. Third-party ESP-DL/ZXing allocations can leave ``accounting_complete`` false; context budgets are not a device-wide memory cap or a guarantee of recovery from every backend allocation failure.

TFLite treats ``arena_limit_bytes`` as the probe ceiling, then retains its measured arena requirement plus up to 1024 bytes of headroom within that ceiling; ``arena_bytes`` reports the retained allocation. The temporary probe contributes to the context peak.

For NanoTrack, ``arena_limit_bytes`` covers the resident search and head arenas plus the temporary template arena while it is in use. ``esp_vision_libs_tracker_init_with_template_limit()`` can further limit the template allocation at initialization, for example when other models are sharing the caller's budget.

CPU image scratch uses the configured workspaces. An internal-memory preference selects the internal workspace only when one is reserved; a PSRAM-only workspace remains valid. Pool exhaustion does not silently select another workspace.

Filled rectangles and masked clear write directly to caller-owned GRAY1, GRAY8 and RGB565_LE canvases, including padded or unaligned rows, with zero workspace and no changes to padding. Rectangle outlines also write directly to tightly packed, even-width RGB565_LE canvases with a four-byte aligned base. Other outline layouts use staging and preserve row padding. Histogram inputs, difference images and filter masks may also be borrowed for the synchronous call when their layout is compatible. Neighborhood filters retain workspace for the pixels they modify.

Use ``esp_vision_libs_draw_rectangle_workspace()`` before creating a context when the call needs an operation-specific reservation. The query covers outlines and returns zero for a direct outline or an alignment-safe upper bound for a staged canvas. Filled rectangles need zero workspace on all supported layouts. These bounds apply to an empty context workspace and caller-owned storage.

Use ``esp_vision_libs_image_mask_workspace()`` to size an empty workspace for rectangle, circle and ellipse masks. The bound adds the packed one-bit mask and, when the canvas cannot be borrowed, temporary packed canvas storage. The destination must be caller-owned and independent of the context.

``esp_vision_libs_image_gaussian_workspace()`` returns an alignment-safe reservation for unmasked 3×3 and masked or unmasked 5×5 GRAY8 Gaussian calls with representable Q16 coefficients. Supply the returned size in either workspace pool of an empty context. Radius-two GRAY8 Gaussian and mean filter directly from independently strided rows and support ROI and masks. In-place calls use three rows of workspace. A separate destination needs no row workspace. Other Gaussian configurations may use the usual workspace when the query returns ``ESP_VISION_LIBS_UNSUPPORTED``.

For GRAY8 Canny, ``esp_vision_libs_image_canny_workspace()`` returns the alignment-safe scratch reservation for the source and ROI. The filter uses caller-owned source and destination pixels and a three-row gradient buffer. It blurs the full destination, writes edge pixels inside the ROI and preserves row padding. Exact in-place operation is supported.

Eligible 3×3 GRAY8 mean, median, mode, midpoint, erosion and dilation calls use the two-row reservation returned by ``esp_vision_libs_image_gray3_workspace()``, with or without a mask. Separate destination pixels need no row workspace for single-pass operations. GRAY1 order filters and GRAY1 and RGB565 morphology use packed rows, including when called from Python. Open and close need three rows. GRAY8 and RGB565 hat operations need four rows, while GRAY1 hat operations need three.

For RGB565 radius-one mean filtering, ``esp_vision_libs_image_rgb565_mean3_workspace()`` gives the two-row in-place workspace for the full image width, including with an ROI or a mask. A disjoint destination needs no row workspace.

Use ``esp_vision_libs_image_filter_workspace()`` to size an empty workspace for full-frame in-place global histogram equalization, mean, rank filters, convolution, Gaussian, Laplacian, bilateral and morphology operations. The query accounts for the actual source and mask layouts, kernel radius and alignment. It includes temporary pixels for layouts that require staging. For histograms, ``esp_vision_libs_image_histogram_workspace()`` uses the bin counts, image layout and optional difference image. Histogram output arrays and threshold bookkeeping use separate storage.

``esp_vision_libs_match_template_workspace()`` gives the reservation for exhaustive matching with column statistics and returns zero for eligible diamond searches. Both searches require a live context. The direct arithmetic operations accept a null context and return ``ESP_VISION_LIBS_UNSUPPORTED`` when their format, geometry or options require generic workspace.

ESP32-P4 and ESP32-S31 can opt in to PPA fills with ``CONFIG_ESP_VISION_LIBS_PPA_FILL``. Eligible unmasked Libs clears and solid rectangles write directly into packed, aligned GRAY8 or RGB565 PSRAM buffers. The camera reserves priority from initialization to confirmed shutdown. During the reservation, drawing uses the existing software path. The experimental threshold is 64 KiB of pixels per fill. The ESP-IDF client is shared outside the Libs context. An attempted hardware transaction reports incomplete context memory accounting.

``CONFIG_ESP_VISION_LIBS_PPA_SRM`` enables eligible unit-scale crops, mirrors and right-angle transforms between separate, packed, aligned GRAY8 or RGB565 PSRAM images of the same format. It uses software when flash encryption is enabled. Non-unit scaling stays in software because PPA resampling can change the pixels selected by nearest-neighbor interpolation. ``CONFIG_ESP_VISION_LIBS_PPA_BLEND`` enables eligible opaque, unmasked RGB565 draws between separate PSRAM images. Both require at least 64 KiB of destination pixels and share the camera reservation with Fill. An admitted hardware operation returns after the synchronous transfer and cache synchronization.

``esp_vision_libs_draw_image()`` composites matching GRAY8 or RGB565 image operands directly into caller-owned rows for explicit 1:1 draws without centering, mirroring, transposing, channel extraction or palettes. Clipping, source ROI, constant alpha, destination masks and padded or unaligned rows are supported. Pass NULL as the context to request this scratch-free path. If the configuration requires a context, the call returns ``ESP_VISION_LIBS_UNSUPPORTED`` before modifying the destination and may be retried with a live context. The opt-in ESP32-P4 and ESP32-S31 PIE backend blends aligned GRAY8 spans of at least 64 pixels against their existing destination pixels in compatible tasks.

With both a 256-entry RGB565 color palette and a 256-entry alpha palette, explicit nearest-neighbor draws from GRAY8 to RGB565_LE can write directly into the destination rows. This supports source ROI, clipping, mirroring, global alpha, black background and padded rows. Use a live context, set ``rgb_channel`` to -1 and disable masking, centering, transposition, channel-first extraction and palette-first processing. The workspace query returns zero for this path. It uses a 256-byte stack table for the combined alpha weights.

Other eligible explicit nearest and bilinear draws from GRAY8 with palettes to RGB565, and RGB565 to GRAY8 without palettes, can stage only the affected destination rows. ``esp_vision_libs_draw_image_workspace()`` returns sufficient reservation for eligible configurations, including alignment and source staging where needed. A zero reservation can still require a live context. Other configurations can report ``ESP_VISION_LIBS_UNSUPPORTED`` from the query and retain their existing drawing backend.

Other native RGB565 draws may borrow non-overlapping, tightly packed, four-byte-aligned, even-width source and destination buffers when the GPU is disabled and the draw uses no mask, transpose, palette or channel extraction. Row scratch is allocated before the first destination write. Other layouts and transforms retain staging, with RGB565 staged writeback preserving destination row padding.

``esp_vision_libs_jpeg_encode_into()`` writes tightly packed GRAY8 or RGB565 input to a fixed caller-owned output buffer without a context or an allocation; RGB565 also requires natural alignment. Quality is 1–100, capacity cannot exceed ``INT_MAX``, and the output descriptor and storage must not overlap each other, the input descriptor or the input pixels. Initial argument validation failure leaves the output lengths unchanged. Later failures leave them zero and can modify output bytes; capacity exhaustion returns ``BUFFER_TOO_SMALL`` without the required size. Use ``esp_vision_libs_image_encode()`` if you need that size. ``esp_vision_libs_jpeg_validate()`` checks supported 8-bit Huffman JPEG structure and tables without decoding entropy data. Width and height must each be 1–65535 and match the SOF0/1/2 dimensions; the image must have 1–4 components and end at EOI. A successful check does not guarantee decodability, and a false result can indicate a valid unsupported JPEG.

On ESP32-P4 and ESP32-S31 codec builds with PSRAM enabled and flash encryption disabled, ``CONFIG_ESP_VISION_LIBS_P4_JPEG_ENCODER`` defaults to enabled. For repeated encodes, call ``esp_vision_libs_jpeg_encoder_create(dma_bytes, &encoder)`` once. The handle owns an IDF engine and cache-aligned PSRAM outside the context budget. Budget the requested bitstream size plus 1024 bytes of driver headroom, cache-line rounding and engine overhead. Check the creation status. When disabled, creation returns ``UNSUPPORTED`` and leaves the handle NULL.

Pass the handle to ``esp_vision_libs_jpeg_encoder_encode_into()`` before the usual fixed-buffer arguments. Hardware reads tightly packed, 16-byte-aligned GRAY8 or RGB565_LE in DMA-capable PSRAM. Both dimensions must be below 16384. Grayscale uses whole 8×8 blocks regardless of chroma sampling. RGB565_LE requires whole 16×16 blocks for 4:2:0 or 16×8 blocks for 4:2:2. For RGB565_LE, AUTO selects 4:2:0 through quality 35, 4:2:2 through 59 and software 4:4:4 above that. A NULL handle, other valid inputs, hardware errors or insufficient private scratch use software. The original ``esp_vision_libs_jpeg_encode_into()`` always uses software.

A valid hardware bitstream is copied to the caller's output through EOI. No DMA alignment is required for that output. The JPEG bytes, size and decoded colors may differ from software. A short caller buffer returns ``BUFFER_TOO_SMALL`` with both lengths zero. Concurrent use of a handle returns ``BUSY``. Wait for all calls to finish before calling ``esp_vision_libs_jpeg_encoder_destroy(&encoder)``.

``esp_vision_libs_image_encode()`` and the growing JPEG API can read GRAY8 and naturally aligned RGB565 rows directly with arbitrary valid row padding. The growing API also reads unscaled crops in those formats directly when no pixel transform is requested. The fixed-buffer API has the packed-layout requirements above.

ESP32-S3 always uses software. On ESP32-P4 and ESP32-S31 with PSRAM enabled and flash encryption disabled, ``esp_vision_libs_image_decode()`` prefers hardware for single-scan baseline JPEGs. Grayscale decodes to GRAY8 and color to RGB565_LE. Dimensions must be below 16384 and span whole blocks of 8×8 for grayscale and 4:4:4, 16×8 for 4:2:2 or 16×16 for 4:2:0. Pixel values can differ from software. Build with ``CONFIG_ESP_VISION_LIBS_HW_JPEG_DECODER=n`` for software reproducibility.

RGB565 output uses full-range JPEG YCbCr. The IDF BT.601 preset expands limited-range luma and clips shadows and highlights in full-range JPEGs. Libs programs the DMA2D conversion matrix for its own color decode before the transfer starts. This uses the DMA2D RX callback registration order in IDF 5.5 and 6.x on P4 and IDF 6.1 on S31. If the callback does not configure the matrix, Libs discards the hardware output and retries in software. Grayscale output bypasses color conversion.

Hardware uses cache-aligned DMA-capable PSRAM in the existing workspace. If input is outside DMA-capable PSRAM or lacks 16-byte alignment, the decoder tries to stage it in the remaining workspace. Incompatible layouts, sampling, format conversions, insufficient scratch and driver errors release the temporary space for software decoding. Only a successful decode writes caller pixels, preserving row padding. Temporary IDF driver resources are outside the context budget, so attempting driver creation marks ``accounting_complete`` false.

After ``esp_vision_libs_image_probe()``, use ``esp_vision_libs_image_decode_workspace()`` to size the workspace for JPEG, PNG when enabled, and BMP or PNM decoded to the probed pixel format. PNG requires zero reserved workspace and uses the context's heap allocation budget instead. The caller supplies the destination pixels separately.

Query version and capabilities before selecting an operation. Enabled APIs return ``ESP_VISION_LIBS_UNSUPPORTED`` for unsupported formats or modes. :download:`Complete C example <../../../../components/esp_vision_libs/examples/image_processing/README.md>`

Capability queries expose compiled backends and their task masks, without consumer scheduling facilities. ``pixel_formats`` describes the union of image-operation formats and is zero when IMAGE is disabled. The former operation-name list, family masks and ``nanotrack`` field have been removed; consumers should use the capability bits and enabled declarations instead.

Frame pools, frame leases and asynchronous executors are consumer/platform responsibilities. Libs only borrows image views and buffers for synchronous calls; it does not own camera/LCD/DMA completion or Python object lifetime.

Result publication
~~~~~~~~~~~~~~~~~~

Traditional features, histograms and fixed statistics preserve caller output on admission errors, unsupported input and guard contention. Array results initialize their counts only after admission; failures after execution starts publish zero counts and only capacity errors retain a known requirement. Fixed statistics, regression, template and eye results are staged until backend execution and workspace cleanup both succeed. Model profiling also preserves its fixed summary on failure and publishes module requirements only for a capacity error. Failed pixel destinations and the direct JPEG exception retain their operation-specific rules above.
