# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Workload for prepare.py. Run the generated source with Device Core."""


def resources(label):
    gc.collect()
    for name, flag in (('internal', 1 << 11), ('psram', 1 << 10)):
        pools = esp32.idf_heap_info(esp32.HEAP_DATA | flag)
        print('HEAP', label, name, sum(p[1] for p in pools), max(p[2] for p in pools), gc.mem_free())


def fixture(printed):
    data = bytearray(b'\xff' * 30720)
    if printed:
        glyphs = ((31, 16, 16, 30, 16, 16, 31), (15, 16, 16, 14, 1, 1, 30),
                  (30, 17, 17, 30, 16, 16, 16), (30, 1, 1, 14, 1, 1, 30), (14, 17, 1, 2, 4, 8, 31))
        for y in range(35):
            for x in range(150):
                column = x // 5 % 6
                if column < 5 and glyphs[x // 30][y // 5] & (16 >> column):
                    offset = 2 * ((y + 6) * 320 + x + 8)
                    data[offset], data[offset + 1] = 16, 0
    return image.Image(320, 48, image.RGB565, buffer=data)


def compare(model, case):
    img = fixture(case)
    ref = PreparedLine()
    ref.input_width, ref.input_height = 320, 48
    ref.input_image = image.Image(320, 48, image.RGB565)
    ref.model, ref.charset = model, CHARSET
    box = ((0, 0), (319, 0), (319, 47), (0, 47))
    try:
        model.recognize_ctc(img, CHARSET[:-4])
    except ValueError:
        pass
    else:
        raise AssertionError('short charset accepted')
    for i in range(-1, 3):
        gc.collect()
        start = time.ticks_us()
        ref._prepare_input(img, box)
        crop = time.ticks_diff(time.ticks_us(), start)
        line = ref.input_image
        assert bytes(line.bytearray()) == bytes(img.bytearray())
        before = gc.mem_free()
        start = time.ticks_us()
        raw = model.predict(line)
        middle = time.ticks_us()
        text, score = decode_recognition(raw, CHARSET)
        end = time.ticks_us()
        used = before - gc.mem_free()
        data = first_dict_value(raw)[4]
        crc = binascii.crc32(data)
        length = len(data)
        del raw, data
        gc.collect()
        before = gc.mem_free()
        t0 = time.ticks_us()
        fast, confidence = model.recognize_ctc(line, CHARSET)
        native = time.ticks_diff(time.ticks_us(), t0)
        direct = before - gc.mem_free()
        assert fast == text and abs(confidence - score) < 0.0001, (text, score, fast, confidence)
        print('OCR', case, i, crop, time.ticks_diff(middle, start), time.ticks_diff(end, middle),
              native, '%08x' % binascii.crc32(line.bytearray()), '%08x' % crc, length, confidence,
              binascii.hexlify(fast.encode()).decode() + '.', used, direct)
    assert ref.recognize_box(img, box) == (fast, confidence)
    # Exercise the example's rotation and padding paths as well.
    for region in (((3, 0), (26, 0), (26, 47), (3, 47)), ((0, 4), (151, 4), (151, 44), (0, 44))):
        fast, confidence = ref.recognize_box(img, region)
        text, score = decode_recognition(model.predict(ref.input_image), CHARSET)
        assert fast == text and abs(confidence - score) < 0.0001


def run():
    model = espdl.Model(MODEL, mean=(127.5,) * 3, std=(127.5,) * 3, rgb_swap=True, letterbox=False)
    try:
        resources('loaded')
        for case in (0, 1):
            compare(model, case)
            resources('inference')
    finally:
        model.deinit()


resources('before')
run()
resources('after')
print('OCR_PASS')
