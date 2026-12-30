Image operator backend inventory
================================

:link_to_translation:`zh_CN:[中文]`

This inventory covers traditional image processing and feature detection exposed by Libs and its Python bindings on P4X-EYE, S31 Mosaico, S3 EYE and S3 DevKitC UVC. The board defaults below come from the firmware configuration. Standalone Libs consumers select their own Kconfig options. A hardware backend can run only when the actual parameters, buffer layout and task qualify.

* **Default** means the board firmware builds and can dispatch the hardware path.
* **Opt-in** means the public Libs entry can dispatch the hardware path after a build-time switch is enabled.
* **C** means the applicable operation runs in software. The C implementation can be a direct Libs kernel or a private upstream backend, as detailed below.
* **Diagnostic** means the implementation is outside normal public API dispatch.

Default hardware paths
----------------------

The CV PIE kernels use Libs-owned assembly and C dispatch. P4 and S31 share RISC-V row kernels; S3 uses Xtensa CP3. Compatible calls use caller-owned buffers. Align the base address, row stride and any required scratch at allocation time. Layout requirements vary by operator. S31 requires a task pinned to CPU1 for RISC-V PIE. P4 and S3 use C in migratable tasks on dual-core builds.

Packed YUYV stores Y0, Cb, Y1, Cr. YVYU stores Y0, Cr, Y1, Cb. Older builds interpreted the two chroma channels in reverse. Remove any manual Cb/Cr swap made to compensate, or rebuild with ``CONFIG_ESP_VISION_LIBS_LEGACY_YUV422_CHROMA=y`` to keep the old colors. The option applies to packed image reads, RGB conversion, rendering and JPEG encoding. Raw copies, crop phase, grayscale and single-color conversion are unchanged.

.. list-table::
   :header-rows: 1
   :widths: 31 27 25 35

   * - Operation
     - P4X-EYE and S31 Mosaico
     - S3 EYE / S3 DevKitC UVC
     - Where C still runs
   * - Full-image inversion
     - C
     - CP3 by default on S3-EYE and S3 DevKitC UVC firmware. Standalone Libs requires ``CONFIG_ESP_VISION_LIBS_S3_INVERT_PIE``.
     - For matching input and output offsets modulo 16, C handles the prefix and CP3 handles the aligned interior when at least 64 bytes remain. C handles the tail, shorter spans and mismatched offsets.
   * - AND, NAND, OR, NOR, XOR, XNOR
     - Default PIE for GRAY8 and RGB565 image operands
     - Default CP3 for GRAY8 and RGB565 image operands
     - P4 also handles aligned GRAY8 scalar broadcasts. Other scalar cases, masks and ineligible spans use software. Tightly packed S3 image operands with even row sizes and halfword-aligned addresses can use a 16-bit C loop when CP3 is unavailable.
   * - Add, subtract, reverse subtract, min, max, absolute difference
     - Default PIE for GRAY8 and RGB565 image operands
     - Default CP3 for RGB565. GRAY8 uses C.
     - P4 can broadcast a single pixel of the same format when row sizes, bases and strides are 16-byte aligned and each row has at least 128 bytes. Masked arithmetic and ineligible spans use C.
   * - Single-range GRAY8 to GRAY8
     - P4 threshold PIE handles aligned 16-pixel blocks in rows at least 64 pixels wide when the region has at least 256 pixels. If the input and output start at the same offset modulo 16, a scalar prefix aligns both pointers, even with odd strides. Inversion is supported.
     - C
     - S31, tails, masks, multiple ranges, zero mode and rows outside the vector contract use C.
   * - Single-range GRAY8 to packed bitmap
     - Default PIE for a separate destination. Same-address compaction is opt-in. On S31, rows at least 64 pixels wide can start at any byte offset. PIE processes aligned 16-pixel blocks and scalar code joins the leading and trailing bits without changing padding.
     - Default CP3 for separate buffers and safe same-address compaction. For a 16-byte-aligned source base and widths of at least 64 pixels, S3 also processes whole 16-pixel blocks inside shifted rows. Scalar code joins the prefix and tail without modifying unused bits or padding.
     - Multiple ranges, RGB565/LAB predicates, masks, ROIs and short or ineligible rows.
   * - Packed GRAY8, RGB565 and YUV422 conversion
     - Default PIE for GRAY8 ↔ RGB565 and YUYV/YVYU → GRAY8 or eligible RGB565.
     - Default CP3 for GRAY8 ↔ RGB565 and YUYV/YVYU → GRAY8.
     - On P4 and S31, rows at least 64 pixels wide can start with a scalar prefix if both buffers then align to 16 bytes at the same pixel. YUV to RGB565 also requires an even pixel offset. S3 conversion uses C when either base or row stride fails 16-byte alignment. S3 YUV → RGB565, odd-start YUV → RGB565, palettes and Bayer use software. With S3 pixel acceleration enabled, the GRAY8 to RGB565 fallback uses a 64-entry table for halfword-aligned destinations.
   * - 3×3 GRAY8 median
     - Default PIE for eligible nonzero-rank spans.
     - Default CP3 for eligible rank-four spans.
     - Other ranks on S3, zero rank on P4/S31, bitmap and RGB565 median, and unsupported post-processing or layouts.
   * - 3×3 erosion and dilation, including passes in open, close, top hat and black hat
     - Default PIE for eligible GRAY8 and RGB565 spans.
     - Default CP3 for eligible GRAY8 spans. RGB565 uses C.
     - Bitmap, other window sizes, borders and ineligible spans. With masks, hardware is used only for eligible contiguous selected spans.
   * - 3×3 GRAY8 Gaussian
     - Default PIE for the aligned full-frame default blur.
     - C.
     - ROI, masks, unsharp, nondefault coefficients, larger windows, borders and ineligible rows.
   * - Solid rectangle fills and grayscale alpha compositing
     - Dual-core S31 Libs and Mosaico firmware enable both ``CONFIG_ESP_VISION_LIBS_DRAW_FILL_PIE`` and ``CONFIG_ESP_VISION_LIBS_DRAW_COMPOSITE_PIE`` by default. P4X-EYE firmware enables fills by default.
     - C.
     - On S31 the task must be pinned to CPU1. For spans of at least 80 pixels with matching source and destination offsets modulo 16, a scalar prefix can align both for PIE compositing. Short spans, tails and incompatible layouts use C.

Hardware available as an option
-------------------------------

.. list-table::
   :header-rows: 1
   :widths: 29 32 39

   * - Operation
     - Dispatch
     - Why software remains the default
   * - Same-address GRAY8 threshold on P4/S31
     - Opt-in with ``CONFIG_ESP_VISION_LIBS_THRESHOLD_INPLACE_PIE``.
     - The stores must remain behind unread source pixels. Only safe bitmap compaction layouts can use the vector path.
   * - Half-scale GRAY8 AREA on P4/S31, grayscale alpha compositing and solid rectangle fills in standalone P4 Libs
     - Opt-in with ``CONFIG_ESP_VISION_LIBS_AREA_PIE``, ``CONFIG_ESP_VISION_LIBS_DRAW_COMPOSITE_PIE`` and ``CONFIG_ESP_VISION_LIBS_DRAW_FILL_PIE``.
     - Kernels cover the exact 2×2 average or aligned pixel spans. The general C paths cover other scales, formats, edges and short spans.
   * - Exhaustive grayscale template matching on P4/S31
     - Opt-in dot product with ``CONFIG_ESP_VISION_LIBS_TEMPLATE_PIE``.
     - Only the inner dot product qualifies, with compatible layout and a template width divisible by 16. Search, window statistics and diamond matching remain in C.
   * - PPA clear/fill, unit-scale crops/right-angle transforms, opaque RGB565 compositing on P4/S31
     - Opt-in with ``CONFIG_ESP_VISION_LIBS_PPA_FILL``, ``CONFIG_ESP_VISION_LIBS_PPA_SRM`` and ``CONFIG_ESP_VISION_LIBS_PPA_BLEND``.
     - On P4, the minimum affected span is 320 KiB for paired GRAY8 fill, 384 KiB for RGB565 fill and BLEND, 128 KiB for unit-scale SRM row copies with 250 MHz PSRAM (256 KiB otherwise) and 64 KiB for horizontal mirrors and transposition. Full opaque draws of at least 256 KiB can use SRM when both operations are enabled. S31 keeps the 64 KiB minimum. Camera reservation takes priority.
   * - P4 unscaled RGB565 copies and fills
     - With ``CONFIG_ESP_VISION_LIBS_RGB565_PIE``, row copies can use PIE when the source is pixel aligned, the destination, strides and row length are 16-byte aligned and the span is at least 128 bytes. On P4, a shifted source uses scalar copies at both ends to keep vector loads inside the row. The P4X-EYE firmware enables PIE fills by default. ``CONFIG_ESP_VISION_LIBS_DRAW_FILL_PIE`` also covers unmasked clears. A visible row span of at least 64 bytes can start at any whole-pixel address. Scalar stores cover both ends and PIE writes only aligned 16-byte blocks. A full-width fill with tight stride and an offset base can combine rows into a single span. Short rows remain scalar even when combined. On P4, fill dispatch and stores use about 1.5 KiB of IRAM with PIE alone and about 2.6 KiB with both PIE and PPA fills enabled. Check the link map for your configuration. A rejection before DMA can reuse the validated context. Errors after DMA propagate to the caller.
     - PPA requires DMA-visible PSRAM with an aligned output and size. Dirty cache lines require writeback before DMA, and the CPU must invalidate the output before reuse. Uniform GRAY8 fills can write two identical bytes per RGB565 word only when the picture width and clipped horizontal edges are even.
   * - P4 and S31 JPEG decode
     - With PSRAM enabled and flash encryption disabled, P4 and S31 codec builds default to ``CONFIG_ESP_VISION_LIBS_HW_JPEG_DECODER``.
     - Hardware writes private workspace. The decoder commits pixels only on success and uses software for incompatible layouts or hardware errors. Pixel values can differ from software.
   * - S3 AHB GDMA
     - General Libs transfers still use software.
     - Sharing this resource with the camera and display requires ownership and cache synchronization support.

Software and remaining upstream backends
----------------------------------------

.. list-table::
   :header-rows: 1
   :widths: 34 34 42

   * - Operation
     - Direct Libs software coverage
     - Remaining dependency or reason
   * - Threshold, point math, conversion and pixels
     - Pixel access, packed comparisons and arithmetic, common GRAY1/GRAY8/RGB565 threshold layouts, scalar palette and packed color conversion.
     - Generic combinations can call the private imlib renderer/filter. Interior Bayer → RGB565 crops use a private C debayer row kernel. Color reconstruction and boundary handling stay in software.
   * - Neighborhood filters and edges
     - Bounded rows for eligible mean, median, mode, midpoint, morphology, 3×3/5×5 grayscale filters and GRAY8 Canny. Eligible in-place filters keep the rows they still need.
     - Other kernels, radii, formats and options retain the private imlib filter paths. The existing PIE kernels cover particular stencils, quantization and formats.
   * - Geometry, drawing and masks
     - Common packed crops, flips, transpose, same-format resize, filled rectangles, masks and opaque or alpha composition use direct paths where eligible.
     - Generic transforms and drawing use private imlib paths where needed, including unsupported interpolation or draw combinations, complex rasterization and text. Clipping, palettes and transparency restrict PPA coverage.
   * - Statistics and regression
     - Direct histogram scans for supported layouts and C percentile, threshold and summary queries.
     - Generic statistics and regression use private C routines, including borrowed input where compatible. These paths need exact bins, thresholds and accumulated values.
   * - Template, blobs, eye, lines, segments, circles, rectangles, AprilTag, QR and barcodes
     - Eligible template searches have native C paths and an optional P4/S31 dot product.
     - Other detectors retain private imlib algorithms. P4X-EYE barcode support uses ZXing. Candidate generation, connected components and geometric fitting still run in software. Rectangle compatibility is tracked separately from hardware dispatch.
   * - Codecs
     - BMP and PPM use software codecs. JPEG retains a software fallback. PNG decoding is a separate build option.
     - JPEG/BMP/PPM retain private upstream codecs. Firmware camera/preview/capture may use platform JPEG facilities through separate APIs. Libs codec admission is independent of those paths.

For alignment, workspace and aliasing contracts, see :doc:`usage`. The practical Python rules for caller-owned outputs are in :doc:`../../api-reference/image`.

Board PIE acceptance
--------------------

Run the explicit ``board_pie_probe`` hardware check on the same physical board with the PIE options covered by this probe disabled (A) and enabled (B). Keep the drawing options identical in both builds and test them separately. S3-EYE and S3 DevKitC UVC each use five including inversion. P4X-EYE and S31 Mosaico each use four. Keep the board, USB topology, clock configuration and fixed inputs unchanged. Save JSON output from A1, B1, B2 and A2, including the final status.

Extract the two matching CI builds. The comparison reads each build's ``flasher_args.json``, ``release-build-identity.json``, application binary, bootloader, partition table and effective ``sdkconfig`` (also accepted as ``debug/sdkconfig``). Review the source delta and independently verify the programmed application bytes before using each build on the board. Run the comparison below.

.. code-block:: bash

   python3 tools/ci/compare_board_pie.py A1.jsonl B1.jsonl B2.jsonl A2.jsonl \
     --baseline-build "$BASELINE_BUILD" --candidate-build "$CANDIDATE_BUILD"

The command validates build identity, the planned configuration changes and exact pixel equivalence. It reports the latency thresholds and any cases that need review or resampling. The linker map and target dispatch checks are separate evidence. They establish which kernels are eligible and which paths actually execute.
