# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check the lifetime of P4X-EYE exported thumbnail buffers."""
import binascii
import gc
import image


def main():
    frame = image.Image(320, 240, image.RGB565)
    frame.draw_rectangle((0, 0, 320, 240), color=(255, 0, 0), fill=True)
    thumb = frame.copy(x_scale=0.5, y_scale=0.5)
    view = thumb.bytearray()
    checksum = binascii.crc32(view)
    del thumb
    gc.collect()
    frame.clear()
    for _ in range(50):
        thumb = frame.copy(x_scale=0.5, y_scale=0.5)
        assert binascii.crc32(thumb.bytearray()) != checksum
    assert binascii.crc32(view) == checksum

    # A write aliases the image until the exported bytearray changes size.
    view = thumb.bytearray()
    view[1] = 77
    assert thumb.bytearray()[1] == 77
    view.append(1)
    view[1] = 22
    assert thumb.bytearray()[1] == 77 and len(thumb.bytearray()) == 38400
    print('HALF_VIEW_PASS')


main()
