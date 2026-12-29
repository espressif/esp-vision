# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""P4 RGB565 copy and H.264 timing. Run unchanged for both allocator settings."""
import gc
import time
import image
import h264
import esp32


def stats(values):
    ordered = sorted(values)
    return [ordered[(len(ordered) * p - 1) // 100] for p in (50, 95, 100)]


def run(frame, encoder, automatic, rounds=100):
    copy_us = []
    encode_us = []
    total_us = []
    collections = 0
    gc.collect()
    if not automatic:
        gc.disable()
    try:
        for i in range(rounds):
            # Preserve allocation pressure from both the resized image and encoded bytes.
            frame.draw_rectangle((i, 96, 24, 20), color=(255, 255, 0), fill=True)
            free = gc.mem_free()
            start = time.ticks_us()
            thumb = frame.copy(x_scale=0.5, y_scale=0.5)
            middle = time.ticks_us()
            packet = encoder.encode(frame)
            end = time.ticks_us()
            assert (thumb.width(), thumb.height()) == (160, 120)
            assert thumb.get_pixel(10, 10) == frame.get_pixel(20, 20)
            assert packet.startswith(b'\x00\x00\x00\x01') or packet.startswith(b'\x00\x00\x01')
            copy_us.append(time.ticks_diff(middle, start))
            encode_us.append(time.ticks_diff(end, middle))
            total_us.append(time.ticks_diff(end, start))
            thumb = packet = None
            if gc.mem_free() > free:
                collections += 1
            if not automatic and i % 10 == 9:
                gc.collect()
    finally:
        gc.enable()
    gc.collect()
    print('MIX', automatic, 'copy', stats(copy_us), 'encode', stats(encode_us),
          'pair', stats(total_us), 'heap_rebounds', collections, 'free', gc.mem_free(),
          'heap_data', esp32.idf_heap_info(esp32.HEAP_DATA))


def main():
    frame = image.Image(320, 240, image.RGB565)
    encoder = h264.H264Encoder(320, 240)
    try:
        for automatic in (True, False, False, True):
            frame.clear()
            for x, color in ((0, (255, 0, 0)), (110, (0, 255, 0)), (220, (0, 0, 255))):
                frame.draw_rectangle((x, 0, 100, 240), color=color, fill=True)
            run(frame, encoder, automatic)
    finally:
        encoder.close()
    print("MEMORY_MIX_PASS")


main()
