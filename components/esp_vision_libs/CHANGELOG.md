# Changelog

Component versions are independent of the ESP-VISION firmware version. Entries describe source/package changes; registry availability is determined by the published version listing.

## Unreleased

- Check nearest-neighbor bounds once per row and use aligned RGB565 palette stores on little-endian targets. Keep byte stores for odd addresses.

- Batch grayscale histogram updates and 3×3 means, reuse histogram storage for equalization and skip Canny gradients below the low threshold.

- Clip solid shape spans and integer-scale glyph runs before drawing. Gather grayscale mask bits four at a time.

- Borrow model-sized RGB565 lines that need no rotation during OCR inference. Reuse repeated INT8 exponentials within each CTC decode while preserving summation order.

- Extract YUYV and YVYU luma in aligned 16-pixel blocks with S3 CP3 when pixel acceleration is enabled.

- Enable PIE rectangle fills and grayscale alpha compositing by default on dual-core S31 for tasks pinned to CPU1. Speed up matching-offset blends, contiguous copies, masked grayscale filters and scalar conversion fallbacks.

- Build reusable hardware JPEG encoders by default on supported P4 and S31 codec builds with PSRAM and without flash encryption. The fixed-buffer API remains software-only.

- Use PIE for P4 RGB565 copies from pixel-aligned sources with scalar edges and reduce short fill overhead. Update the P4, S3 and S31 vector examples.

- Keep the DMA2D callback wrapper linked when hardware JPEG decoding is enabled and the application only calls PPA.

- Prefer hardware JPEG decoding on ESP32-P4 and ESP32-S31 for compatible baseline images in Libs and MicroPython. ESP32-S3 continues to use software. Convert JPEG YCbCr to RGB565 at full range in the same DMA transfer to preserve shadows and highlights. Stage output in the existing workspace and retry in software when hardware cannot complete the decode.

## 0.1.0

- Avoid a spurious ESP-DL model load error while constructing the empty Libs graph before loading the verified asset.

- Correct Cb/Cr interpretation in packed YUYV and YVYU pixel reads, RGB conversion, PIE, rendering and JPEG encoding. Set `CONFIG_ESP_VISION_LIBS_LEGACY_YUV422_CHROMA=y` to retain the previous reversed colors.

- Use PIE for the aligned interior of ESP32-P4 and ESP32-S31 GRAY8, RGB565 and YUV422 conversion rows at least 64 pixels wide when both buffers can be aligned at the same pixel. Preserve YUV chroma pairs and use software for incompatible offsets. On P4, unroll scalar YUV422 luma extraction and check the yield timer every eight rows for packed nearest-neighbor outputs narrower than 64 pixels.

- Accelerate single-range GRAY8 bitmap packing on ESP32-S31 for shifted rows at least 64 pixels wide. Preserve unused output bits and the existing opt-in for in-place packing. Skip vector dispatch for masked GRAY8 median and morphology runs shorter than 16 pixels on ESP32-S31.

- Process aligned 16-pixel blocks inside shifted GRAY8 bitmap rows on ESP32-S3. Preserve adjacent bits and padding during in-place packing. Use halfword operations for eligible bitwise and GRAY8 to RGB565 fallbacks in S3 vector builds. Skip CP3 bitwise and arithmetic probes for misaligned image pairs or a single row shorter than eight pixels. Align matching input and output offsets with a scalar prefix for optional S3 CP3 inversion.

- Include an optional ESP32-S3 vector configuration in the image example. Align CP3 median and morphology workspaces without increasing the reservation overhead. Skip S3 vector dispatch for masked GRAY8 runs shorter than 16 pixels.

- Vectorize the aligned interior of single-range P4 GRAY8 threshold rows with matching input and output offsets, including in-place images with odd strides.

- Reuse the guarded P4 fill path on PPA fallback. Peel partial vectors per row and combine contiguous offset rows without changing the minimum width for PIE.

- Select P4 PPA by operation and byte count. Add aligned RGB565 row copies, PIE clears and clipped fills, paired grayscale fills and single-source DMA for full opaque draws.

- Use ESP32-P4 PIE for eligible GRAY8 and RGB565 scalar arithmetic, GRAY8 scalar logical operations and single-range GRAY8 binary output. Include a P4 vector configuration in the image example.

- Add optional GRAY8 and RGB565 JPEG encoder handles for ESP32-P4 and ESP32-S31 with reusable PSRAM scratch. Keep the original fixed-buffer encoder allocation-free and software-only.

- Draw indexed GRAY8 images with color and alpha palettes directly to RGB565 for eligible nearest-neighbor transforms.

- Bound eligible image draws to the affected rows and expose their workspace size.

- Add synchronous result allocators for single-scan detection with optional legacy geometry rules. Keep fixed-buffer calls and result structures compatible.

- Add public ESPDET workspace preparation after model loading.

- Add a public workspace query for in-place RGB565 radius-one mean filtering.

- Include the bilingual model example guides in generated component documentation.

- Ship a standalone C++ model inference example using public metadata, raw image inference, ESPDet tasks and explicit cleanup without Python or Runtime.

- Support deferred NanoTrack template assets with synchronous init-time borrowing; retain search/head resources and keep configured-template callers unchanged.

- Preserve feature, statistics and profile outputs on admission failure; stage fixed results until execution and cleanup succeed, and invalidate array counts after execution failures.

- Remove the mixed API source layer: keep global capabilities in core, execution-mode queries in model, and image validation beside image operations.

- Keep OCR orientation, padding and input packing in the OCR task instead of generic model preprocessing.

- Keep neutral pixel layout helpers in the image layer and route imlib color conversion through private backend kernels without changing the retained calculations.

- Remove frame pools, leases and executor contracts/prototypes from Libs; keep asynchronous execution and external frame ownership in the consumer/platform. Update the header reference and package requirements.

- Document all public-header functions, their parameter ownership and build gates; provide package-local Doxygen generation and document current failure-output limits.

- Separate memory codec admission and format probing from private imlib decoding/encoding, and keep JPEG structure validation in the image layer.

- Separate traditional vision task admission from private imlib feature/blob adapters, retaining the OpenMV MIT notices.

- Separate image operation admission from private imlib filtering, drawing, arithmetic, transform and statistics implementations.

- Align the model/task guide and bilingual usage notes with task-neutral model loading, caller-owned task configurations and handle-address cleanup.

- Fix TFLite-only model linking by sharing UTF-8 validation without enabling the ESP-DL OCR kernel.

- Publish separate headers and build options for image processing, features, codecs, barcodes, inference and NanoTrack. Resolve inference packages when enabled.

- Provide bounded software JPEG encoding into caller-owned storage.

- Precompute sampling and quantization terms for eligible RGB565-to-INT8 ESP-DL preprocessing. Use temporary context workspace and preserve the input tensor bytes and synchronous call contract.

- Remove undefined signed shifts from bicubic interpolation coefficients without changing sampled pixel results.

- Draw eligible packed RGB565 images directly into caller-owned output using bounded row scratch, avoiding full-image staging and writeback. Retain the general path for other layouts and transforms, and use ROI-aware row copies for its RGB565 commit.

- Define one canonical empty threshold predicate without changing the ABI layout; preserve per-item inversion and result code positions. Keep neutral grayscale draw/scalar values exact and binary pixel stores and blob code masks unsigned.

- Support PSRAM-only CPU image scratch while preserving explicit workspace budgets and exhaustion behavior. Propagate TFLite Micro arena allocation failures through checked build-time adaptations of the pinned dependency.

- Provide the public C API for standalone C/C++ applications; interpreter firmware integration remains a separate consumer adaptation.

- Add synchronous native image processing, drawing, filtering, statistics, features, memory codecs, ESP-DL/TFLite inference and NanoTrack through the C ABI.
- Consolidate canonical imlib, ZXing, OCR and NanoTrack sources inside the component, retaining original notices and private backend dependencies.
- Provide caller-owned complex results, explicit COPY/BORROW asset lifetimes, resource accounting and capability profiles.
- Add registry metadata, self-contained package documentation, a downloadable C example and archive validation.

- Provide a resource-only profile with a bounded C ABI context and explicit disabled capabilities.
