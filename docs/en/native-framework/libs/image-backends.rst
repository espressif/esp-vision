Image operator backend inventory
================================

:link_to_translation:`zh_CN:[中文]`

This inventory covers traditional image processing and feature detection through the standalone Libs C API. Defaults come from the Libs build. Firmware consumers choose board-specific settings as part of their integration. Hardware dispatch also requires eligible parameters, buffer layouts and tasks.

* **Default** means the Libs build can dispatch the hardware path for the stated chip and operation.
* **Opt-in** means the public Libs entry can dispatch the hardware path after a build-time switch is enabled.
* **C** means the applicable operation runs in software. The C implementation can be a direct Libs kernel or a private upstream backend, as detailed below.
* **Diagnostic** means the implementation is outside normal public API dispatch.

Vector dispatch by chip
-----------------------

The CV PIE kernels use Libs-owned assembly and C dispatch. P4 and S31 share RISC-V row kernels; S3 uses Xtensa CP3. Compatible calls use caller-owned buffers. Align the base address, row stride and any required scratch at allocation time. Layout requirements vary by operator. S31 requires a task pinned to CPU1 for RISC-V PIE. P4 and S3 use C in migratable tasks on dual-core builds.

.. list-table::
   :header-rows: 1
   :widths: 31 27 25 35

   * - Operation
     - ESP32-P4 and ESP32-S31
     - ESP32-S3
     - Where C still runs
   * - AND, NAND, OR, NOR, XOR, XNOR
     - Default PIE for GRAY8 and RGB565 image operands
     - Opt-in CP3 for GRAY8 and RGB565 with ``CONFIG_ESP_VISION_LIBS_S3_BITWISE_PIE``.
     - Scalars, masks, ROIs and spans outside the vector contract.
   * - Add, subtract, reverse subtract, min, max, absolute difference
     - Default PIE for GRAY8. Enable ``CONFIG_ESP_VISION_LIBS_RGB565_PIE`` for RGB565.
     - Opt-in CP3 for RGB565 with ``CONFIG_ESP_VISION_LIBS_S3_PIXEL_PIE``. GRAY8 uses C.
     - Scalar or masked arithmetic and ineligible spans. S3 still has a separate C implementation for GRAY8.
   * - Single-range GRAY8 to packed bitmap
     - ``CONFIG_ESP_VISION_LIBS_THRESHOLD_PIE`` defaults to on for a separate destination. Same-address compaction is opt-in.
     - Opt-in CP3 with ``CONFIG_ESP_VISION_LIBS_S3_PIXEL_PIE`` for separate buffers and safe same-address compaction.
     - Multiple ranges, RGB565/LAB predicates, masks, ROIs and short or ineligible rows.
   * - Packed GRAY8, RGB565 and YUV422 conversion
     - Opt-in PIE with ``CONFIG_ESP_VISION_LIBS_CONVERSION_PIE`` for GRAY8 ↔ RGB565 and YUYV/YVYU → GRAY8 or eligible RGB565.
     - Opt-in CP3 with ``CONFIG_ESP_VISION_LIBS_S3_PIXEL_PIE`` for GRAY8 ↔ RGB565.
     - S3 conversion uses C when either base or row stride fails 16-byte alignment. YUV on S3, odd-start YUV → RGB565, palettes and Bayer use software.
   * - 3×3 GRAY8 median
     - Opt-in PIE with ``CONFIG_ESP_VISION_LIBS_MEDIAN_PIE`` for eligible nonzero-rank spans.
     - Opt-in CP3 with ``CONFIG_ESP_VISION_LIBS_S3_MEDIAN_PIE`` for eligible rank-four spans.
     - Other ranks on S3, zero rank on P4/S31, bitmap and RGB565 median, and unsupported post-processing or layouts.
   * - 3×3 erosion and dilation, including passes in open, close, top hat and black hat
     - Opt-in PIE with ``CONFIG_ESP_VISION_LIBS_MORPHOLOGY_PIE`` for eligible GRAY8 and RGB565 spans.
     - Opt-in CP3 with ``CONFIG_ESP_VISION_LIBS_S3_MORPHOLOGY_PIE`` for eligible GRAY8 spans. RGB565 uses C.
     - Bitmap, other window sizes, borders and ineligible spans. With masks, hardware is used only for eligible contiguous selected spans.
   * - 3×3 GRAY8 Gaussian
     - Default PIE for the aligned full-frame default blur.
     - C.
     - ROI, masks, unsharp, nondefault coefficients, larger windows, borders and ineligible rows.

Other optional hardware paths
-----------------------------

.. list-table::
   :header-rows: 1
   :widths: 29 32 39

   * - Operation
     - Dispatch
     - Why software remains the default
   * - Same-address GRAY8 threshold on P4/S31
     - Opt-in with ``CONFIG_ESP_VISION_LIBS_THRESHOLD_INPLACE_PIE``.
     - The stores must remain behind unread source pixels. Only safe bitmap compaction layouts can use the vector path.
   * - Full-image inversion on S3
     - Opt-in with ``CONFIG_ESP_VISION_LIBS_S3_INVERT_PIE``. P4/S31 use C.
     - The C loop already reads and writes machine words. A single pass over the same bytes leaves little benefit for CP3.
   * - Half-scale GRAY8 AREA, grayscale alpha compositing and solid rectangle fill on P4/S31
     - Opt-in with ``CONFIG_ESP_VISION_LIBS_AREA_PIE``, ``CONFIG_ESP_VISION_LIBS_DRAW_COMPOSITE_PIE`` and ``CONFIG_ESP_VISION_LIBS_DRAW_FILL_PIE``.
     - Kernels cover the exact 2×2 average or aligned pixel spans. The general C paths cover other scales, formats, edges and short spans.
   * - Exhaustive grayscale template matching on P4/S31
     - Opt-in dot product with ``CONFIG_ESP_VISION_LIBS_TEMPLATE_PIE``.
     - Only the inner dot product qualifies, with compatible layout and a template width divisible by 16. Search, window statistics and diamond matching remain in C.
   * - PPA clear/fill, unit-scale crops/right-angle transforms, opaque RGB565 compositing on P4/S31
     - Opt-in with ``CONFIG_ESP_VISION_LIBS_PPA_FILL``, ``CONFIG_ESP_VISION_LIBS_PPA_SRM`` and ``CONFIG_ESP_VISION_LIBS_PPA_BLEND``.
     - Submission, cache synchronization and completion can exceed the cost of simple copies or fills. Hardware requires eligible aligned PSRAM buffers and at least 64 KiB of destination pixels. Active camera use takes priority and triggers software fallback.
   * - P4 JPEG decode peripheral and S3 AHB GDMA
     - P4 JPEG decode has a private diagnostic build option. S3 AHB GDMA has no public Libs dispatch.
     - The public decoder follows the software codec's format, output and error contract. S3 has no enabled ownership and cache-handoff contract for general-purpose Libs transfers sharing resources with camera and display.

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
     - Other detectors retain private imlib algorithms. Libs uses ZXing when ``CONFIG_ESP_VISION_LIBS_BARCODE`` is enabled. Candidate generation, connected components and geometric fitting still run in software. Rectangle compatibility is tracked separately from hardware dispatch.
   * - Codecs
     - Public image encode/decode uses software JPEG/BMP/PPM. PNG decoding is a separate build option.
     - JPEG/BMP/PPM retain private upstream codecs. Firmware camera/preview/capture may use platform JPEG facilities through separate APIs. Libs codec admission is independent of those paths.

For alignment, workspace and aliasing contracts, see :doc:`usage`.
