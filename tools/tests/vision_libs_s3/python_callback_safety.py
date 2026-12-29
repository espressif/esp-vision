# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""On-device find_blobs callback safety checks; run through Device Core REPL."""

import gc
import image


def check(condition, label):
    if not condition:
        raise AssertionError(label)


def make_blob_image():
    img = image.Image(24, 16, image.GRAYSCALE)
    pixels = img.bytearray()
    for i in range(len(pixels)):
        pixels[i] = 0
    for y in range(3, 11):
        for x in range(4, 14):
            pixels[y * img.width() + x] = 255
    return img


img = make_blob_image()
callback_objects = []


def force_gc(blob):
    gc.collect()
    callback_objects.append((blob.x(), blob.y(), blob.w(), blob.h(), blob.pixels()))
    return True


found = img.find_blobs([(200, 255)], x_stride=1, y_stride=1,
                       area_threshold=10, pixels_threshold=10,
                       threshold_cb=force_gc)
check(len(found) == 1 and callback_objects, "GC-safe typed callback candidate")
check(found[0].pixels() == callback_objects[0][4], "candidate remains valid after callback and GC")

sentinel = RuntimeError("s3-find-blobs-callback-sentinel")


def raise_original(_blob):
    raise sentinel


try:
    img.find_blobs([(200, 255)], x_stride=1, y_stride=1,
                   area_threshold=10, pixels_threshold=10,
                   threshold_cb=raise_original)
except RuntimeError as caught:
    check(caught is sentinel, "callback rethrows the original Python exception object")
else:
    raise AssertionError("find_blobs swallowed a callback exception")
check(len(img.find_blobs([(200, 255)], x_stride=1, y_stride=1,
                         area_threshold=10, pixels_threshold=10)) == 1,
      "workspace and context recover after callback exception")

nested_errors = []


def attempt_reentry(_blob):
    try:
        img.find_blobs([(200, 255)], x_stride=1, y_stride=1,
                       area_threshold=10, pixels_threshold=10)
    except RuntimeError as error:
        nested_errors.append(error)
    return True


img.find_blobs([(200, 255)], x_stride=1, y_stride=1,
               area_threshold=10, pixels_threshold=10,
               threshold_cb=attempt_reentry)
check(len(nested_errors) == 1 and "busy" in str(nested_errors[0]).lower(),
      "same-context algorithm reentry reports BUSY")

before = img.get_pixel(5, 5)
mutation_errors = []


def attempt_input_mutation(_blob):
    try:
        img.set_pixel(5, 5, 17)
    except RuntimeError as error:
        mutation_errors.append(error)
    return True


img.find_blobs([(200, 255)], x_stride=1, y_stride=1,
               area_threshold=10, pixels_threshold=10,
               threshold_cb=attempt_input_mutation)
check(len(mutation_errors) == 1 and "busy" in str(mutation_errors[0]).lower(),
      "input mutation from callback reports BUSY")
check(img.get_pixel(5, 5) == before, "callback cannot modify the input pixels")

# A bytearray obtained before the callback bypasses Image mutator methods and
# is therefore a meaningful adversarial test of the binding's input snapshot.
pixels_alias = img.bytearray()
pixels_before = bytes(pixels_alias)
alias_errors = []


def mutate_input_alias(_blob):
    pixels_alias[5 * img.width() + 5] ^= 0xFF
    return True


try:
    img.find_blobs([(200, 255)], x_stride=1, y_stride=1,
                   area_threshold=10, pixels_threshold=10,
                   threshold_cb=mutate_input_alias)
except RuntimeError as error:
    alias_errors.append(error)
else:
    raise AssertionError("find_blobs accepted mutation through a writable bytearray alias")
check(len(alias_errors) == 1 and
      str(alias_errors[0]) == "Image input cannot be modified in find_blobs callbacks",
      "writable alias mutation reports the frozen input-protection error")
check(bytes(pixels_alias) == pixels_before,
      "writable alias mutation restores every input byte before raising")

# Shortening an external buffer invalidates the Image view. The snapshot
# must outlive the callback when it becomes the image's new storage.
def resize_during_callback(raise_after):
    backing = bytearray(pixels_before)
    external = image.Image(24, 16, image.GRAYSCALE, buffer=backing)

    def resize(_blob):
        backing[16:] = b""
        gc.collect()
        if raise_after:
            raise sentinel
        return True

    try:
        external.find_blobs([(200, 255)], x_stride=1, y_stride=1,
                            area_threshold=10, pixels_threshold=10, threshold_cb=resize)
    except RuntimeError as error:
        if raise_after:
            check(error is sentinel, "preserve callback exception after buffer resize")
        else:
            check("cannot be modified" in str(error), "report changed backing")
    else:
        raise AssertionError("find_blobs accepted a shortened backing buffer")
    gc.collect()
    check(len(backing) == 16, "leave caller's resized bytearray intact")
    check(bytes(external.bytearray()) == pixels_before, "detached image retains all pixels")
    external.set_pixel(0, 0, 123)
    check(external.get_pixel(0, 0) == 123 and backing[0] != 123, "release callback guard and detach")


resize_during_callback(False)
resize_during_callback(True)


merge_img = image.Image(32, 16, image.GRAYSCALE)
merge_pixels = merge_img.bytearray()
for i in range(len(merge_pixels)):
    merge_pixels[i] = 0
for left in (2, 14):
    for y in range(4, 10):
        for x in range(left, left + 6):
            merge_pixels[y * 32 + x] = 255
merge_sentinel = RuntimeError("s3-merge-callback-sentinel")


def raise_merge(_first, _second):
    raise merge_sentinel


try:
    merge_img.find_blobs([(200, 255)], x_stride=1, y_stride=1,
                         area_threshold=10, pixels_threshold=10,
                         merge=True, margin=8, merge_cb=raise_merge)
except RuntimeError as caught:
    check(caught is merge_sentinel, "merge callback rethrows the original exception")
else:
    raise AssertionError("find_blobs swallowed a merge callback exception")
check(len(merge_img.find_blobs([(200, 255)], x_stride=1, y_stride=1,
                              area_threshold=10, pixels_threshold=10)) == 2,
      "merge callback cleanup leaves the image context reusable")

# The merge callback is a separate trampoline and must enforce the same
# snapshot rule as the threshold callback.
merge_pixels_alias = merge_img.bytearray()
merge_pixels_before = bytes(merge_pixels_alias)
merge_mutation_errors = []


def mutate_input_alias_in_merge(_first, _second):
    merge_pixels_alias[4 * 32 + 2] ^= 0xFF
    return True


try:
    merge_img.find_blobs([(200, 255)], x_stride=1, y_stride=1,
                         area_threshold=10, pixels_threshold=10,
                         merge=True, margin=8, merge_cb=mutate_input_alias_in_merge)
except RuntimeError as error:
    merge_mutation_errors.append(error)
else:
    raise AssertionError("find_blobs accepted mutation through merge callback alias")
check(len(merge_mutation_errors) == 1 and
      str(merge_mutation_errors[0]) == "Image input cannot be modified in find_blobs callbacks",
      "merge callback alias mutation reports the frozen input-protection error")
check(bytes(merge_pixels_alias) == merge_pixels_before,
      "merge callback alias mutation restores every input byte before raising")

print("S3_CALLBACK_SAFETY_PASS")
