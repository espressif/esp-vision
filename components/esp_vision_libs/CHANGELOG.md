# Changelog

Component versions are independent of the ESP-VISION firmware version. Entries describe source/package changes; registry availability is determined by the published version listing.

## 0.1.0 — Unreleased

- Add optional GRAY8 and RGB565 JPEG encoder handles for ESP32-P4 and ESP32-S31 with reusable PSRAM scratch. Keep the original fixed-buffer encoder allocation-free and software-only.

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
