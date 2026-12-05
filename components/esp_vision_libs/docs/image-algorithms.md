# Image processing, codecs, and classical vision

Classical vision uses pixel values, colors, edges, or predefined patterns to answer questions about an image. With controlled lighting, camera distance, and backgrounds, these techniques can directly support measurement, alignment, and code reading. The public C headers below describe the interfaces. Optional operations depend on the component configuration and can be queried with `esp_vision_libs_get_capabilities()`.

## Pixels and transforms

A frame has a pixel format, dimensions, and a row stride in bytes. Stride includes padding for alignment or DMA. A region of interest (ROI) is a rectangular part of the source image. GRAY8 uses one byte per pixel and works well for thresholds and edges. RGB565 uses two bytes per pixel and is useful for constrained color displays. To map coordinates from a cropped image back to its source, add the ROI origin.

| Operation | How it works | Typical use |
| --- | --- | --- |
| Pixel access, copy, and crop | Use the format and row stride to address pixels, then read, write, or copy the requested area. | Extract a fixed inspection window, transfer a sensor frame, or make a local preview. |
| Color conversion and color mapping | Convert channels to represent brightness or a different color space, or look up a color for each grayscale value. | Prepare a frame for a grayscale algorithm or make a false-color preview. |
| Resize, mirror, and transpose | Map destination coordinates into the source. Nearest neighbor picks one sample, bilinear interpolation blends four neighbors, and area sampling averages by coverage. | Set the size or orientation of an image. Nearest neighbor preserves discrete mask values. Choose other methods according to the scaling task. |
| Pixel arithmetic, logic, and inversion | Apply saturated addition or subtraction, absolute difference, extrema, or bitwise logic at corresponding pixels. | Highlight frame changes, combine masks, or invert a preview. Frame difference also reacts to exposure changes and camera motion. |
| Drawing, masking, and compositing | Rasterize shapes or text into a canvas, or combine pixels using a mask and opacity. | Mark regions, measurement points, and detection boxes, or limit subsequent processing to an area. |

See the [transform](../include/esp_vision_libs/image/transform.h), [pixel arithmetic](../include/esp_vision_libs/image/math.h), [drawing](../include/esp_vision_libs/image/draw.h), and [image types](../include/esp_vision_libs/image/types.h) headers.

## Filtering, statistics, and segmentation

| Method | How it works | Typical use and trade-offs |
| --- | --- | --- |
| Mean, Gaussian, and bilateral filtering | A mean uses equal weights. Gaussian weights favor nearby pixels. Bilateral weights also depend on the difference in pixel values. | Smooth noise. Bilateral filtering can preserve strong edges at a higher compute cost. |
| Median, percentile, mode, and midpoint filtering | Select a rank from a sorted neighborhood, the most frequent value, or a blend of the minimum and maximum. | Median filtering handles isolated bright and dark noise. Mode is useful for discrete regions. Midpoint is sensitive to local extremes. |
| Convolution, Laplacian, and sharpening | Convolution computes a weighted sum using a kernel. The Laplacian highlights second-order changes. Sharpening boosts high-frequency detail in the source. | Improve the visibility of edges or fine marks. Sharpening can also amplify noise. |
| Simple edges and Canny | The simple method highlights local changes. Canny keeps gradient peaks and links edges using high and low thresholds. | Extract edges for geometric analysis. Lighting, blur, and thresholds affect sensitivity. |
| Histograms, statistics, and equalization | Count pixels by intensity or color range. Use the distribution to compute percentiles and statistics, choose automatic thresholds, or remap intensity using the cumulative distribution. | Measure exposure or contrast in an ROI and improve visibility in dark regions. Local equalization can enhance noise. |
| Thresholding and blobs | Threshold pixels by intensity or color. Blob detection groups connected qualifying pixels and reports properties such as area, bounding box, and centroid. | Count components, follow color markers, or find defects. Lighting affects thresholds, and touching objects can become one region. |
| Morphology | For a bright foreground mask, erosion shrinks the foreground and dilation expands it. Opening erodes then dilates. Closing reverses that order. White top-hat extracts bright details removed by opening, and black-hat extracts dark details filled by closing. | Remove specks, fill small holes, or highlight local bright or dark marks. A large neighborhood can erase details or merge objects. |

A typical workflow crops an ROI, filters and thresholds it into a mask, cleans the mask with morphology, and measures the surviving blobs. See [filters](../include/esp_vision_libs/image/filter.h), [statistics and regression](../include/esp_vision_libs/image/statistics.h), and [blobs](../include/esp_vision_libs/task/blob.h).

## Geometry, templates, and markers

| Method | How it works | Typical use |
| --- | --- | --- |
| Line regression | Fit a dominant line to pixels in an ROI that meet the thresholds. | Estimate the direction of a strip or long edge for simple alignment. |
| Line, segment, circle, and rectangle detection | Hough line and circle detectors accumulate votes from edges. Segment detection finds finite portions of edges and merges nearby results. The rectangle interface reports corners from quadrilateral candidates. | Measure edge angles, find holes, or locate the corners of documents and packages. |
| Grayscale template matching | Compare a fixed patch with local regions using correlation. Exhaustive search covers more positions, while diamond search evaluates fewer candidates. | Find a mark or component at a stable scale and orientation. Large rotations, scale changes, and occlusion reduce match quality. |
| Eye localization | Within a caller-supplied grayscale eye ROI, find a dark center consistent with neighboring image gradients. | Roughly locate a pupil in an existing eye crop. Reflections, closed eyes, and inaccurate crops affect the result. |
| AprilTag | Locate a square boundary, sample its perspective-corrected grid, and decode the ID and orientation for the chosen tag family. Camera intrinsics enable pose estimation. Metric distance also requires the physical tag size and correct calibration. | Robot localization, fixture alignment, and marker tracking. |
| QR | Recover the grid from finder patterns, read its modules, and use Reed–Solomon error correction to recover payload bytes with an explicit length. | Read settings, traceability codes, or links. |
| Code 128 and EAN/UPC | Interpret the widths of bars and spaces, decode according to the symbology, and verify the check symbol to return human-readable text. | Read shipping labels, retail codes, and serials with the optional linear barcode capability. |

See the [geometry](../include/esp_vision_libs/task/geometry.h), [template](../include/esp_vision_libs/task/template.h), [AprilTag](../include/esp_vision_libs/task/tag.h), and [barcode](../include/esp_vision_libs/task/barcode.h) interfaces. [AprilTag paper](https://april.eecs.umich.edu/papers/details.php?name=olson2011tags) · [DENSO WAVE on QR error correction](https://www.qrcode.com/en/about/error_correction.html)

## Image codecs

An encoder turns pixels into bytes for storage or transfer. A decoder reconstructs pixels from a supported stream. The probe reads dimensions and format information so an application can plan its buffers. JPEG structural validation and full decoding provide different coverage.

| Format | How it works | Typical use and Libs coverage |
| --- | --- | --- |
| JPEG | The common lossy path applies a discrete cosine transform to pixel blocks, quantizes coefficients, and entropy-encodes them. Chroma subsampling can reduce size further. | Photos and camera snapshots. Libs encodes and decodes supported JPEG streams. Heavy compression can distort fine lines and barcode edges. |
| PNG | Reversible scanline filters prepare the data for DEFLATE compression. The format can carry transparency. | Icons, sharp graphics, and lossless exchange. The optional Libs decoder composites transparency against a background and reads the default image of an APNG. |
| BMP and PNM | A header describes dimensions and layout, with pixels stored in relatively simple rows or sample sequences. | Debugging, fixed test inputs, and interchange with host tools. Libs supports subsets of these formats. See the API for their limits. |

See the [in-memory codec API](../include/esp_vision_libs/image/codec.h). [ITU‑T JPEG specification](https://www.itu.int/itu-t/recommendations/rec.aspx?id=2633&lang=en) · [W3C PNG specification](https://www.w3.org/TR/png-3/)

[Component README](../README.md) · [Image processing example](../examples/image_processing/README.md) · [简体中文](image-algorithms.zh_CN.md)
