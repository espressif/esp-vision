# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Run on both the S2 baseline and S3 firmware through the public Device Core REPL."""

import gc
import image
import json
import os
import struct
import time
import ubinascii

WORK_DIR = globals().get("VISION_TEST_WORK_DIR", "/flash/vision-libs-tests")


def check(condition, label):
    if not condition:
        raise AssertionError(label)


def write_bytes(path, data):
    stream = open(path, "wb")
    try:
        stream.write(data)
    finally:
        stream.close()


def read_bytes(path):
    stream = open(path, "rb")
    try:
        return stream.read()
    finally:
        stream.close()


def jpeg_sof_info(data):
    check(len(data) >= 4 and data[0] == 0xFF and data[1] == 0xD8,
          "saved JPEG starts with SOI")
    position = 2
    frame = None
    saw_eoi = False
    while position < len(data):
        check(data[position] == 0xFF, "JPEG marker prefix is present")
        while position < len(data) and data[position] == 0xFF:
            position += 1
        check(position < len(data), "JPEG marker code is present")
        marker = data[position]
        position += 1
        if marker == 0xD9:
            saw_eoi = True
            break
        if marker == 0x00:
            raise AssertionError("stuffed byte appeared before JPEG scan data")
        if marker == 0x01 or 0xD0 <= marker <= 0xD7:
            continue
        check(position + 2 <= len(data), "JPEG segment length is present")
        segment_length = (data[position] << 8) | data[position + 1]
        check(segment_length >= 2 and position + segment_length <= len(data),
              "JPEG segment stays within the encoded bytes")
        if 0xC0 <= marker <= 0xCF and marker not in (0xC4, 0xC8, 0xCC):
            check(segment_length >= 11, "JPEG SOF contains at least one component")
            precision = data[position + 2]
            height = (data[position + 3] << 8) | data[position + 4]
            width = (data[position + 5] << 8) | data[position + 6]
            component_count = data[position + 7]
            check(segment_length == 8 + 3 * component_count,
                  "JPEG SOF component table length is valid")
            sampling = []
            component_position = position + 8
            for component in range(component_count):
                sampling.append(data[component_position + 1])
                component_position += 3
            frame = {
                "marker": marker,
                "precision": precision,
                "width": width,
                "height": height,
                "components": component_count,
                "sampling": tuple(sampling),
            }
        if marker == 0xDA:
            scan_start = position + segment_length
            check(frame is not None, "JPEG SOF precedes image scan")
            saw_eoi = data.find(b"\xff\xd9", scan_start) >= 0
            break
        position += segment_length
    check(frame is not None, "JPEG contains a supported start-of-frame marker")
    check(saw_eoi, "JPEG image scan reaches EOI")
    return frame


def expected_jpeg_sampling():
    configured = globals().get("VISION_EXPECTED_JPEG_SAMPLING")
    if configured is not None:
        return tuple(configured)
    try:
        machine = os.uname().machine.upper()
    except Exception:
        machine = ""
    # ESP32-P4's hardware encoder uses 4:2:2; the software encoder default is
    # 4:2:0. Tests can override this with the expected SOF component bytes.
    if "P4" in machine:
        return (0x21, 0x11, 0x11)
    return (0x22, 0x11, 0x11)


def stats_for(image_obj):
    stats = image_obj.get_statistics()
    hist = image_obj.get_histogram()
    bins = hist.bins()
    total = 0.0
    for value in bins:
        total += value
    check(abs(total - 1.0) < 0.01, "normalized grayscale histogram")
    percentile = hist.get_percentile(0.5)
    threshold = hist.get_threshold()
    derived = hist.get_statistics()
    check(derived.mean() == stats.mean(), "histogram statistics alias")
    check(0 <= percentile.value() <= 255, "histogram percentile range")
    check(0 <= threshold.value() <= 255, "histogram threshold range")
    return (stats.mean(), stats.median(), stats.mode(), stats.stdev(), stats.min(), stats.max(),
            percentile.value(), threshold.value(), len(bins))


def make_qr_image():
    # Independent QR version 1 / ECC-L matrix for the alphanumeric payload.
    rows = (
        "111111100010101111111", "100000100000101000001", "101110101010001011101",
        "101110100000101011101", "101110100101101011101", "100000100111001000001",
        "111111101010101111111", "000000001010000000000", "111011111010111000100",
        "001110010111001101111", "010110110101000101101", "000011001011110011000",
        "100001110101001101100", "000000001010010100111", "111111101010111111100",
        "100000101010010100011", "101110101010101110011", "101110100101010011010",
        "101110101101001101101", "100000101101110010011", "111111101001001110001",
    )
    scale = 8
    quiet = 4
    side = (len(rows) + quiet * 2) * scale
    qr = image.Image(side, side, image.GRAYSCALE)
    pixels = qr.bytearray()
    for i in range(len(pixels)):
        pixels[i] = 255
    for y, row in enumerate(rows):
        for x, bit in enumerate(row):
            if bit == "1":
                x0 = (x + quiet) * scale
                y0 = (y + quiet) * scale
                for dy in range(scale):
                    offset = (y0 + dy) * side + x0
                    for dx in range(scale):
                        pixels[offset + dx] = 0
    return qr


def write_bmp(path):
    width = 3
    height = 2
    row_bytes = width * 3
    stride = (row_bytes + 3) & ~3
    # BMP rows are bottom-up, BGR, and each row is aligned to four bytes.
    bottom_up = (
        bytes((255, 255, 0, 255, 0, 255, 0, 255, 255)) + b"\x00" * (stride - row_bytes) +
        bytes((0, 0, 255, 0, 255, 0, 255, 0, 0)) + b"\x00" * (stride - row_bytes)
    )
    pixel_bytes = len(bottom_up)
    dib = struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, pixel_bytes, 0, 0, 0, 0)
    file_header = struct.pack("<2sIHHI", b"BM", 14 + len(dib) + pixel_bytes, 0, 0, 14 + len(dib))
    write_bytes(path, file_header + dib + bottom_up)


def main():
    result = {}
    pixel = image.Image(8, 6, image.GRAYSCALE)
    raw = pixel.bytearray()
    for i in range(len(raw)):
        raw[i] = (i * 17 + 3) & 255
    pixel.set_pixel(3, 2, 211)
    check(pixel.get_pixel(3, 2) == 211, "grayscale get/set pixel")

    copied = pixel.copy(roi=(1, 1, 4, 3))
    check(copied is not pixel and copied.width() == 4 and copied.height() == 3,
          "copy default returns a cropped new image")
    cropped = image.Image(8, 6, image.GRAYSCALE)
    cropped_out = cropped.crop(roi=(1, 1, 4, 3))
    check(cropped_out is not cropped and cropped.width() == 4 and cropped.height() == 3 and
          cropped_out.width() == 4 and cropped_out.height() == 3,
          "crop default mutates the source descriptor and returns a new wrapper")
    cropped_out.set_pixel(1, 1, 123)
    check(cropped.get_pixel(1, 1) == 123, "crop result aliases the source pixel buffer")
    scaled = image.Image(8, 8, image.GRAYSCALE)
    scaled_out = scaled.scale(x_scale=0.5, y_scale=0.5)
    check(scaled_out is not scaled and scaled.width() == 4 and scaled.height() == 4 and
          scaled_out.width() == 4 and scaled_out.height() == 4,
          "scale default mutates the source descriptor and returns a new wrapper")
    scaled_out.set_pixel(1, 1, 77)
    check(scaled.get_pixel(1, 1) == 77, "scale result aliases the source pixel buffer")
    rgb = image.Image(3, 2, image.RGB565)
    rgb.set_pixel(0, 0, (255, 0, 0))
    gray = rgb.to_grayscale()
    check(gray is not rgb and rgb.format() == image.GRAYSCALE and gray.format() == image.GRAYSCALE,
          "to_grayscale default mutates the source descriptor and returns a new wrapper")
    result["pixels_transform"] = (
        pixel.get_pixel(3, 2), copied.get_pixel(0, 0), copied.width(), copied.height(),
        cropped_out is cropped, cropped.width(), cropped.height(), cropped_out.get_pixel(1, 1),
        scaled_out is scaled, scaled.width(), scaled.height(), scaled_out.get_pixel(1, 1),
        gray is rgb, rgb.format(), gray.get_pixel(0, 0)
    )

    mean_image = image.Image(5, 5, image.GRAYSCALE)
    mean_pixels = mean_image.bytearray()
    for i in range(len(mean_pixels)):
        mean_pixels[i] = 0
    mean_pixels[12] = 255
    # OpenMV's legacy binding requires ksize positionally; it is not a keyword arg.
    mean_result = mean_image.mean(1)
    check(mean_result is mean_image, "mean returns the input image")
    median_image = image.Image(5, 5, image.GRAYSCALE)
    median_pixels = median_image.bytearray()
    for i in range(len(median_pixels)):
        median_pixels[i] = (i * 13) & 255
    median_result = median_image.median(1)
    check(median_result is median_image, "median returns the input image")
    result["filters"] = (mean_image.get_pixel(2, 2), mean_image.get_pixel(1, 1),
                         median_image.get_pixel(2, 2), median_image.width(), median_image.height())

    drawing = image.Image(12, 12, image.GRAYSCALE)
    line_result = drawing.draw_line(1, 1, 10, 1, color=200)
    rect_result = drawing.draw_rectangle(3, 3, 4, 3, color=120, thickness=1)
    check(line_result is drawing and rect_result is drawing, "drawing methods return the same image")
    result["drawing"] = (drawing.get_pixel(5, 1), drawing.get_pixel(3, 3), drawing.get_pixel(6, 5))

    histogram_image = image.Image(4, 1, image.GRAYSCALE)
    histogram_image.bytearray()[:] = bytes((0, 64, 128, 255))
    result["statistics"] = stats_for(histogram_image)

    blob_image = image.Image(24, 16, image.GRAYSCALE)
    blob_pixels = blob_image.bytearray()
    for i in range(len(blob_pixels)):
        blob_pixels[i] = 0
    for y in range(3, 11):
        for x in range(4, 14):
            blob_pixels[y * 24 + x] = 255
    callback_seen = []

    def threshold_callback(blob):
        gc.collect()
        callback_seen.append((blob.x(), blob.y(), blob.w(), blob.h(), blob.pixels()))
        return blob.pixels() >= 50

    blobs = blob_image.find_blobs([(200, 255)], x_stride=1, y_stride=1,
                                  area_threshold=10, pixels_threshold=10,
                                  x_hist_bins_max=4, y_hist_bins_max=4,
                                  threshold_cb=threshold_callback)
    check(len(blobs) == 1 and len(callback_seen) == 1, "find_blobs typed threshold callback")
    blob = blobs[0]
    check(blob.w() > 0 and blob.h() > 0 and blob.area() == blob.w() * blob.h(),
          "blob bounding-box result fields")
    check(len(blob.corners()) == 4 and len(blob.min_corners()) == 4,
          "blob keeps both corner sets")
    rejected_blobs = blob_image.find_blobs(
        [(200, 255)], x_stride=1, y_stride=1, area_threshold=10, pixels_threshold=10,
        threshold_cb=lambda candidate: False,
    )
    check(len(rejected_blobs) == 0, "find_blobs callback can reject candidates")
    result["blob"] = (blob.x(), blob.y(), blob.w(), blob.h(), blob.pixels(), blob.area(),
                       blob.count(), blob.perimeter(), tuple(blob.corners()), tuple(blob.min_corners()),
                       tuple(blob.x_hist_bins()), tuple(blob.y_hist_bins()), len(callback_seen))

    merge_image = image.Image(32, 16, image.GRAYSCALE)
    merge_pixels = merge_image.bytearray()
    for i in range(len(merge_pixels)):
        merge_pixels[i] = 0
    merge_calls = []
    for left in (2, 14):
        for y in range(4, 10):
            for x in range(left, left + 6):
                merge_pixels[y * 32 + x] = 255

    def merge_callback(first, second):
        merge_calls.append((first.x(), second.x()))
        return True

    merged = merge_image.find_blobs(
        [(200, 255)], x_stride=1, y_stride=1, area_threshold=10, pixels_threshold=10,
        merge=True, margin=8, merge_cb=merge_callback,
    )
    check(len(merge_calls) > 0, "find_blobs typed merge callback")
    result["merge_callback"] = (len(merge_calls), len(merged),
                                 tuple((item.x(), item.y(), item.w(), item.h(), item.count()) for item in merged))

    qr_image = make_qr_image()
    qr_results = qr_image.find_qrcodes()
    check(len(qr_results) == 1, "QR code fixture result count")
    qr = qr_results[0]
    check(qr.payload() == "ESP-VISION S2", "QR payload text")
    check(len(qr.corners()) == 4 and qr.version() == 1 and qr.ecc_level() == 1 and
          qr.data_type() == 2 and qr.is_alphanumeric() and not qr.is_numeric(),
          "QR complex result fields")
    result["qrcode"] = (qr.payload(), tuple(qr.rect()), tuple(qr.corners()), qr.version(),
                        qr.ecc_level(), qr.mask(), qr.data_type(), qr.eci(), qr.is_alphanumeric())

    base_directory = WORK_DIR
    try:
        os.stat(base_directory)
    except OSError:
        os.mkdir(base_directory)
    directory = base_directory + "/run-" + str(time.ticks_ms())
    os.mkdir(directory)
    pgm_path = directory + "/known.pgm"
    bmp_path = directory + "/known.bmp"
    png_path = directory + "/known.png"
    jpg_path = directory + "/roundtrip.jpg"
    bad_path = directory + "/bad.pgm"
    files = (pgm_path, bmp_path, png_path, jpg_path, bad_path)
    display_obj = None
    try:
        pgm_pixels = bytes((0, 64, 128, 255, 10, 20, 30, 40, 50, 60, 70, 80))
        write_bytes(pgm_path, b"P5\n4 3\n255\n" + pgm_pixels)
        write_bmp(bmp_path)
        png_bytes = ubinascii.unhexlify(
            "89504e470d0a1a0a0000000d4948445200000002000000020802000000fdd49a73"
            "0000001249444154789c63f8cfc0c000c20cff8100001fee05fb0bd9688b00000000"
            "49454e44ae426082"
        )
        write_bytes(png_path, png_bytes)
        pgm = image.Image(pgm_path)
        bmp = image.Image(bmp_path)
        png_load_failed = False
        try:
            image.Image(png_path)
        except OSError:
            png_load_failed = True
        check(png_load_failed, "PNG decoding reports an unsupported format")
        check(pgm.format() == image.GRAYSCALE and pgm.width() == 4 and pgm.height() == 3,
              "PGM file decodes to grayscale")
        check(pgm.get_pixel(3, 0) == 255 and pgm.get_pixel(2, 1) == 30,
              "PGM decoded pixels")
        check(bmp.format() == image.RGB565 and bmp.width() == 3 and bmp.height() == 2,
              "BMP file decodes to RGB565")
        check(tuple(bmp.get_pixel(0, 0)) == (255, 0, 0), "BMP decoded red pixel")

        saved = image.Image(8, 8, image.RGB565)
        saved.clear()
        saved.draw_rectangle(1, 1, 6, 6, color=(255, 0, 0), fill=True)
        saved.save(jpg_path, quality=90)
        jpeg = image.Image(jpg_path)
        jpeg_bytes = bytes(jpeg.bytearray())
        check(jpeg.format() == image.JPEG and jpeg_bytes[:2] == b"\xff\xd8",
              "JPEG save/load preserves compressed image representation")
        jpeg_frame = jpeg_sof_info(jpeg_bytes)
        check(jpeg_frame["precision"] == 8 and jpeg_frame["width"] == 8 and
              jpeg_frame["height"] == 8 and jpeg_frame["components"] == 3,
              "saved JPEG SOF reports an 8x8 8-bit RGB image")
        check(jpeg_frame["sampling"] == expected_jpeg_sampling(),
              "saved JPEG SOF uses the board's expected chroma sampling")
        print("S3_JPEG_SOF=" + json.dumps({
            "bytes": len(jpeg_bytes), "width": jpeg_frame["width"],
            "height": jpeg_frame["height"], "components": jpeg_frame["components"],
            "sampling": jpeg_frame["sampling"],
        }))

        write_bytes(bad_path, b"P5\n4 3\n255\nshort")
        bad_read_failed = False
        try:
            image.Image(bad_path)
        except OSError:
            bad_read_failed = True
        except ValueError:
            bad_read_failed = True
        check(bad_read_failed, "malformed image errors through the Python boundary")
        missing_failed = False
        try:
            image.Image(directory + "/missing.pgm")
        except OSError:
            missing_failed = True
        check(missing_failed, "missing file maps to OSError")
        check(image.Image(pgm_path).get_pixel(3, 0) == 255, "VFS usable after failed file reads")

        import display
        display_obj = display.Display()
        display_obj.clear()
        display_obj.write(pgm_path, roi=(0, 0, 3, 2), fit=False)
        display_obj.write(jpg_path, x=2, y=2, x_scale=0.5, y_scale=0.5, fit=False)
        display_obj.write(bmp_path, roi=(0, 0, 2, 2), fit=False)
        result["files_display"] = (
            pgm.format(), pgm.width(), pgm.height(), pgm.get_pixel(3, 0),
            bmp.format(), bmp.width(), bmp.height(), tuple(bmp.get_pixel(0, 0)),
            png_load_failed, len(png_bytes), jpeg.format(), jpeg_frame["width"],
            jpeg_frame["height"], jpeg_frame["sampling"],
            bad_read_failed, missing_failed, display_obj.width(), display_obj.height(),
        )
    finally:
        if display_obj is not None:
            display_obj.deinit()
        for path in files:
            try:
                os.remove(path)
            except OSError:
                pass
        os.rmdir(directory)

    gc.collect()
    print("S3_COMPAT_GOLDEN=" + json.dumps(result))
    print("S3_COMPATIBILITY_PASS")


main()
