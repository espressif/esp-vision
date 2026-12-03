# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

import binascii
import esp32
import gc
import hashlib
import h264
import image
import json
import time

WIDTH = 320
HEIGHT = 240


def draw_motion(frame, index):
    frame.clear()
    frame.draw_rectangle(8 + ((index * 13) % 232), 12 + ((index * 9) % 160),
                         62, 55, color=(230, 48, 35), fill=True)
    frame.draw_circle(40 + ((index * 11) % 234), 65 + ((index * 6) % 130),
                      22, color=(45, 239, 66), fill=True)


def psram_free():
    return sum(heap[1] for heap in esp32.idf_heap_info(4 | 1024))


def run_h264(nonce, count):
    gc.collect()
    before = psram_free()
    frame = image.Image(WIDTH, HEIGHT, image.RGB565)
    reports, encoded = [], []
    encoder = h264.H264Encoder(WIDTH, HEIGHT, fps=30, gop=15)
    try:
        for index in range(count):
            draw_motion(frame, index)
            samples = [frame.get_pixel(x, y)
                       for y in (24, 72, 120, 168, 216)
                       for x in (24, 72, 120, 168, 216, 264, 296)]
            start = time.ticks_us()
            value = bytes(encoder.encode(frame))
            elapsed_us = time.ticks_diff(time.ticks_us(), start)
            encoded.append(value)
            reports.append(dict(index=index, input=samples, bytes=len(value),
                                keyframe=encoder.keyframe(), elapsedUs=elapsed_us))
    finally:
        encoder.close()

    payload = b"".join(encoded)
    del encoder, frame, encoded, value
    gc.collect()
    meta = dict(nonce=nonce, frames=reports, bytes=len(payload),
                sha256=binascii.hexlify(hashlib.sha256(payload).digest()).decode())
    print("EV_H264_META " + json.dumps(meta))
    for offset in range(0, len(payload), 570):
        part = binascii.b2a_base64(payload[offset:offset + 570]).strip().decode()
        print("EV_H264_PART %d %s" % (offset, part))
    del payload, meta, reports
    gc.collect()
    print("EV_H264_DONE " + json.dumps(dict(nonce=nonce, psramBefore=before, psramAfter=psram_free())))
