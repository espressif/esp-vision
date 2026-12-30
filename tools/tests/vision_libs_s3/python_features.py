# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise AprilTag and the configured Python line-segment contract."""

import gc
import image
import os


def check(condition, label):
    if not condition:
        raise AssertionError(label)


def make_tag16h5_id0():
    # Same 80x80 GRAY8 fixture as vision_libs_s2/geometry_contract.c:
    # Tag16h5 ID 0, codeword 0x231b, a one-cell border and two quiet cells.
    side = 80
    scale = 8
    offset = (side - 6 * scale) // 2
    tag = image.Image(side, side, image.GRAYSCALE)
    pixels = tag.bytearray()
    for i in range(len(pixels)):
        pixels[i] = 255
    for y in range(6):
        for x in range(6):
            white = (x != 0 and y != 0 and x < 5 and y < 5 and
                     ((0x231B >> (15 - ((y - 1) * 4 + x - 1))) & 1) != 0)
            value = 255 if white else 0
            for row in range(scale):
                start = (offset + y * scale + row) * side + offset + x * scale
                for col in range(scale):
                    pixels[start + col] = value
    return tag


def make_half_covered_rectangle():
    # Same 64x64 GRAY8 pattern as the S2 geometry fixture. Half-covered
    # boundary pixels produce a unique EDL gradient maximum.
    side = 64
    img = image.Image(side, side, image.GRAYSCALE)
    pixels = img.bytearray()
    for i in range(len(pixels)):
        pixels[i] = 0
    for y in range(12, 52):
        for x in range(12, 52):
            coverage = 255
            if x == 12 or x == 51:
                coverage = 128
            if y == 12 or y == 51:
                coverage = (coverage + 1) // 2
            pixels[y * side + x] = coverage
    return img


def check_tag(tag):
    check(tag.id == 0, "AprilTag fixture decodes ID 0")
    check(tag.family == image.TAG16H5, "AprilTag family is TAG16H5")
    check(tag.hamming == 0, "AprilTag has no corrected bits")
    check(38 <= tag.cx <= 42 and 38 <= tag.cy <= 42,
          "AprilTag centroid matches the centered fixture")
    check(len(tag.corners) == 4, "AprilTag returns four corners")
    check(0.0 <= tag.goodness <= 1.0 and 0.0 <= tag.decision_margin <= 1.0,
          "AprilTag scores use normalized values")


def main():
    tag_image = make_tag16h5_id0()
    detected = tag_image.find_apriltags(
        roi=(0, 0, 80, 80), families=image.TAG16H5, pose=False)
    check(len(detected) == 1, "S2 positive fixture finds exactly one AprilTag")
    check_tag(detected[0])
    gc.collect()

    # pose defaults to True in py_image.c. Omitting the keyword exercises that
    # public default and the additional pose-estimation allocations.
    posed = tag_image.find_apriltags(roi=(0, 0, 80, 80), families=image.TAG16H5)
    check(len(posed) == 1, "default-pose call finds exactly one AprilTag")
    check_tag(posed[0])
    for value in (posed[0].x_translation, posed[0].y_translation,
                  posed[0].z_translation, posed[0].x_rotation,
                  posed[0].y_rotation, posed[0].z_rotation):
        check(value == value and abs(value) < 1000000,
              "pose components are finite")
    gc.collect()

    rectangle = make_half_covered_rectangle()
    # Mosaico and Chatbot intentionally keep the OpenMV unavailable stub.
    board = os.uname().machine.upper().replace("-", "_")
    disabled = board.startswith(("ESP32_S31_MOSAICO", "ESP32_S31_CHATBOT"))
    if not globals().get("VISION_TEST_LINE_SEGMENTS", not disabled):
        try:
            rectangle.find_line_segments(threshold=100)
        except OSError as error:
            check("unavailable" in str(error), "disabled line segment API reports unavailability")
        else:
            raise AssertionError("line segment API unexpectedly enabled")
        print("S3_PYTHON_FEATURES_PASS apriltag_id=0 segments=disabled")
        return
    segments = rectangle.find_line_segments(
        roi=(0, 0, 64, 64), merge_distance=0, max_theta_diff=15, threshold=100)
    # Python retains OpenMV's axis-gradient handling. Native Libs defaults
    # to both axes and has a separate four-edge contract.
    check(len(segments) == 2 and sorted(line.y1() for line in segments) == [12, 51],
          "OpenMV horizontal rectangle edges")
    for segment in segments:
        x1, y1, x2, y2 = segment.line()
        check(0 <= x1 < 64 and 0 <= y1 < 64 and 0 <= x2 < 64 and 0 <= y2 < 64,
              "EDL segment endpoints remain in the ROI")
        check(y1 == y2 and segment.length() >= 30, "horizontal segment spans the rectangle")

    print("S3_PYTHON_FEATURES_PASS apriltag_id=0 segments=" + str(len(segments)))


main()
