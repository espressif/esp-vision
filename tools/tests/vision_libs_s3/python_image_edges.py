# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Public Python edge cases for S3 migration, run from the Device Core REPL."""

import image


def check(condition, label):
    if not condition:
        raise AssertionError(label)


def binary_fixture():
    obj = image.Image(8, 4, image.BINARY)
    for y in range(1, 3):
        for x in range(2, 4):
            obj.set_pixel(x, y, 1)
    return obj


def check_binary_values(obj, expected, label):
    values = []
    for y in range(obj.height()):
        for x in range(obj.width()):
            values.append(obj.get_pixel(x, y))
    check(values == expected, label)


def main():
    # Alpha blending must use the existing destination pixels as its background.
    background = image.Image(4, 2, image.GRAYSCALE)
    background.bytearray()[:] = bytes((180,) * 8)
    dark_source = image.Image(4, 2, image.GRAYSCALE)
    dark_source.bytearray()[:] = bytes((0,) * 8)
    check(background.draw_image(dark_source, alpha=0) is background,
          "draw_image alpha=0 returns self")
    check(list(background.bytearray()) == [180] * 8,
          "draw_image alpha=0 preserves the destination")
    background.draw_image(dark_source, alpha=128)
    for value in background.bytearray():
        check(80 <= value <= 100, "draw_image alpha blends over destination")

    # Scalar add is in-place, saturates at 255, and returns the original image.
    arithmetic = image.Image(6, 1, image.GRAYSCALE)
    arithmetic.bytearray()[:] = bytes((0, 1, 127, 254, 255, 200))
    returned = arithmetic.add(1)
    check(returned is arithmetic, "add(1) returns self")
    check(list(arithmetic.bytearray()) == [1, 2, 128, 255, 255, 201],
          "add(1) saturates grayscale values")

    # Negative scale is a horizontal mirror, with dimensions unchanged.
    source = image.Image(4, 1, image.GRAYSCALE)
    source.bytearray()[:] = bytes((10, 50, 130, 240))
    mirrored = image.Image(4, 1, image.GRAYSCALE)
    mirrored.bytearray()[:] = bytes((0, 0, 0, 0))
    check(mirrored.draw_image(source, x_scale=-1.0) is mirrored,
          "negative-scale draw_image returns self")
    check(list(mirrored.bytearray()) == [240, 130, 50, 10],
          "negative x scale mirrors the source")

    # Overlapping source and destination storage must be staged before drawing.
    alias = image.Image(4, 1, image.GRAYSCALE)
    alias.bytearray()[:] = bytes((10, 20, 30, 40))
    check(alias.draw_image(alias, x=1) is alias, "self draw_image returns self")
    check(list(alias.bytearray()) == [10, 10, 20, 30],
          "self-overlap uses the original source snapshot")

    # Compressed JPEG operands are decoded before they are drawn.
    jpeg_source = image.Image(8, 8, image.GRAYSCALE)
    jpeg_source.bytearray()[:] = bytes((160,) * 64)
    jpeg = jpeg_source.to_jpeg(quality=100, subsampling=image.JPEG_SUBSAMPLING_444, copy=True)
    check(jpeg.format() == image.JPEG and jpeg.width() == 8 and jpeg.height() == 8,
          "JPEG fixture is a compressed 8x8 image")
    jpeg_target = image.Image(8, 8, image.GRAYSCALE)
    jpeg_target.bytearray()[:] = bytes((0,) * 64)
    check(jpeg_target.draw_image(jpeg) is jpeg_target, "JPEG draw_image returns self")
    check(150 <= jpeg_target.get_pixel(4, 4) <= 170,
          "JPEG draw_image decodes source pixels")

    palette_target = image.Image(2, 2, image.GRAYSCALE)
    try:
        palette_target.draw_image(0, color_palette=1)
    except ValueError:
        pass
    else:
        raise AssertionError("disabled predefined palettes must raise ValueError")

    # The old Python parser saturates threshold endpoints before format matching.
    gray = image.Image(4, 1, image.GRAYSCALE)
    gray.bytearray()[:] = bytes((0, 1, 250, 255))
    gray_bitmap = gray.binary([(-10, 1)], to_bitmap=True, copy=True)
    check_binary_values(gray_bitmap, [1, 1, 0, 0],
                        "negative grayscale threshold endpoint saturates to zero")
    high_bitmap = gray.binary([(250, 999)], to_bitmap=True, copy=True)
    check_binary_values(high_bitmap, [0, 0, 1, 1],
                        "high grayscale threshold endpoint saturates to 255")

    # For GRAY1, (30, 180) is a nonempty Python threshold that cannot match
    # the 0..1 pixel domain. Keep its slot and invert semantics through Libs.
    binary = binary_fixture()
    original = []
    for y in range(binary.height()):
        for x in range(binary.width()):
            original.append(binary.get_pixel(x, y))
    empty = [(30, 180)]
    empty_bitmap = binary.binary(empty, to_bitmap=True, copy=True)
    check_binary_values(empty_bitmap, [0] * 32, "GRAY1 impossible threshold matches none")
    empty_inverted = binary.binary(empty, invert=True, to_bitmap=True, copy=True)
    check_binary_values(empty_inverted, [1] * 32, "GRAY1 impossible threshold inverts to all")

    mixed = [(30, 180), (1, 1), (40, 70)]
    mixed_bitmap = binary.binary(mixed, to_bitmap=True, copy=True)
    check_binary_values(mixed_bitmap, original, "mixed GRAY1 empty and valid thresholds")
    mixed_inverted = binary.binary(mixed, invert=True, to_bitmap=True, copy=True)
    check_binary_values(mixed_inverted, [1] * 32,
                        "mixed GRAY1 empty threshold preserves per-item inversion")

    callbacks = []

    def record_blob(blob):
        callbacks.append((blob.code(), blob.x(), blob.y(), blob.w(), blob.h()))
        return True

    blobs = binary.find_blobs(mixed, invert=False, x_stride=1, y_stride=1,
                              area_threshold=1, pixels_threshold=1,
                              threshold_cb=record_blob)
    check(len(blobs) == 1 and blobs[0].code() == 2,
          "find_blobs retains the valid threshold's original code bit")
    check(len(callbacks) == 1 and callbacks[0] == (2, 2, 1, 2, 2),
          "find_blobs callback runs only for the valid threshold")

    callbacks = []
    inverted_blobs = binary.find_blobs(
        [(30, 180), (0, 1)], invert=True, x_stride=1, y_stride=1,
        area_threshold=1, pixels_threshold=1, threshold_cb=record_blob,
    )
    check(len(inverted_blobs) == 1 and inverted_blobs[0].code() == 1 and
          inverted_blobs[0].rect() == (0, 0, 8, 4),
          "inverted empty predicate selects the full image at its original slot")
    check(len(callbacks) == 1 and callbacks[0][0] == 1,
          "inverted empty-predicate callback runs once")

    histogram = binary.get_histogram([(30, 180), (1, 1)], invert=True, bins=2).bins()
    check(len(histogram) == 2 and abs(histogram[0] - (56.0 / 60.0)) < 0.02 and
          abs(histogram[1] - (4.0 / 60.0)) < 0.02,
          "histogram preserves per-threshold inversion and duplicate sample weights")
    regression = binary.get_regression(
        [(30, 180), (0, 1)], invert=True, x_stride=1, y_stride=1,
        area_threshold=1, pixels_threshold=1,
    )
    check(regression is not None,
          "regression sees pixels selected by an inverted empty predicate")
    check_binary_values(binary, original, "threshold calls do not modify their input")

    # RGB565 L above the LAB domain is likewise an empty predicate.
    rgb = image.Image(4, 2, image.RGB565)
    rgb.set_pixel(0, 0, (255, 0, 0))
    rgb.set_pixel(1, 0, (0, 255, 0))
    rgb.set_pixel(2, 0, (0, 0, 255))
    rgb.set_pixel(3, 0, (255, 255, 255))
    rgb.set_pixel(0, 1, (0, 0, 0))
    rgb.set_pixel(1, 1, (255, 255, 0))
    rgb.set_pixel(2, 1, (0, 255, 255))
    rgb.set_pixel(3, 1, (255, 0, 255))
    rgb_empty = [(101, 255, -128, 127, -128, 127)]
    rgb_none = rgb.binary(rgb_empty, to_bitmap=True, copy=True)
    check_binary_values(rgb_none, [0] * 8, "RGB565 L>100 threshold matches none")
    rgb_all = rgb.binary(rgb_empty, invert=True, to_bitmap=True, copy=True)
    check_binary_values(rgb_all, [1] * 8, "RGB565 L>100 threshold inverts to all")
    rgb_mixed = rgb.binary([(0, 100, -128, 127, -128, 127)] + rgb_empty,
                           to_bitmap=True, copy=True)
    check_binary_values(rgb_mixed, [1] * 8,
                        "mixed RGB565 valid and empty threshold list")

    print("S3_IMAGE_EDGES_PASS")


main()
