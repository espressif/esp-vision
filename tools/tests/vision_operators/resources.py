# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Repeated YUV conversion with reused outputs. Set LOOPS before executing."""
import binascii
import esp32
import gc
import image
import micropython


def snapshot(stage):
    gc.collect()
    free = gc.mem_free()
    stack = getattr(micropython, 'stack_use', None)
    for name, flag in (('internal', 1 << 11), ('psram', 1 << 10)):
        pools = esp32.idf_heap_info(esp32.HEAP_DATA | flag)
        print('RESOURCE', stage, name, sum(p[1] for p in pools), max(p[2] for p in pools),
              free, stack() if stack else -1)


def repeat(n):
    assert n > 0
    w, h = 320, 48
    data = bytearray(bytes((76, 85, 76, 255, 29, 255, 29, 107)) * (w * h // 4))
    src = image.Image(w, h, image.YUV422, buffer=data)
    target = image.Image(w, h, image.RGB565)
    expected = binascii.crc32(b'\x00\xf8\x00\xf8\x1f\x00\x1f\x00' * (w * h // 4))
    for i in range(n + 1):
        assert src.to_rgb565(out=target) is target
        assert binascii.crc32(target.bytearray()) == expected
        if i == 0:
            snapshot('warm')
    snapshot('end')
    print('REPEATED', n, '%08x' % expected)


snapshot('start')
repeat(globals().get('LOOPS', 1000))
snapshot('released')
print('RESOURCE_PASS')
