# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Compare LCD drawing across firmware builds using identical RGB565 input.

Set VISION_DRAW_CORE (0/1), VISION_DRAW_CASE (benchmark/capture), and optionally
VISION_DRAW_FRAMES/TRIALS before execution. Capture mode retains the submitted
canvas after mutating and releasing its source, for a public host screen capture.
Submit timings include rendering; wait timings are residual transfer waits.
Heap snapshots measure retained allocation, not instantaneous peak or stack use.
"""
import binascii
import display
import errno
import esp32
import gc
import image
import json
import machine
import time

CORE = globals().get("VISION_DRAW_CORE", 0)
CASE = globals().get("VISION_DRAW_CASE", "benchmark")
FRAMES = globals().get("VISION_DRAW_FRAMES", 20)
TRIALS = globals().get("VISION_DRAW_TRIALS", 3)
assert CORE in (0, 1) and CASE in ("benchmark", "capture")


def crc(frame):
    return binascii.crc32(frame.bytearray()) & 0xFFFFFFFF


def pattern():
    frame = image.Image(320, 240, image.RGB565)
    colors = ((248, 0, 0), (0, 252, 0), (0, 0, 248), (248, 252, 248))
    for y in range(0, 240, 20):
        for x in range(0, 320, 20):
            frame.draw_rectangle(x, y, 20, 20,
                                 color=colors[(x // 20 + y // 20) % 4], fill=True)
    frame.draw_rectangle(13, 17, 91, 67, color=(248, 124, 16), fill=True)
    frame.draw_line(0, 0, 319, 239, color=(0, 0, 0), thickness=3)
    return frame


def heap():
    gc.collect()
    return {"gc_free": gc.mem_free(),
            "regions": [tuple(region) for region in esp32.idf_heap_info(esp32.HEAP_DATA)]}


def close(lcd):
    for attempt in range(201):
        try:
            lcd.deinit()
            return
        except OSError as error:
            if not error.args or error.args[0] != errno.EBUSY or attempt == 200:
                raise
            time.sleep_ms(1)


def raw_render_check(frame):
    canvas = image.Image(240, 240, image.RGB565)
    canvas.draw_rectangle(0, 0, 240, 240, color=(0, 0, 0), fill=True)
    canvas.draw_image(frame, 0, 30, x_scale=0.75, y_scale=0.75)
    result = crc(canvas)
    del canvas
    return result


lcd = display.Display(worker_core=CORE)
try:
    frame = pattern()
    input_crc = crc(frame)
    rendered_crc = raw_render_check(frame)
    lcd.write(frame, fit=True)
    print("DRAW_BUFFER_IDENTITY", json.dumps({"chip": machine.unique_id().hex(),
          "cpu_hz": machine.freq(), "core": CORE, "input_crc": input_crc,
          "raw_render_crc": rendered_crc, "width": lcd.width(), "height": lcd.height()}))
    if CASE == "capture":
        ticket = lcd.write_async(frame, fit=True)
        frame.draw_rectangle(0, 0, 320, 240, color=(8, 8, 8), fill=True)
        assert crc(frame) != input_crc
        del frame
        gc.collect()
        lcd.wait(ticket)
        lcd.flush()
        print("DRAW_BUFFER_CAPTURE_READY", json.dumps(lcd.media_info()))
        while True:
            time.sleep_ms(1000)
    else:
        for trial in range(TRIALS):
            modes = ("sync", "async") if trial % 2 == 0 else ("async", "sync")
            for mode in modes:
                rows = []
                before = heap()
                for index in range(FRAMES):
                    start = time.ticks_us()
                    if mode == "sync":
                        lcd.write(frame, fit=True)
                        end = time.ticks_us()
                        submitted = end
                    else:
                        ticket = lcd.write_async(frame, fit=True)
                        submitted = time.ticks_us()
                        lcd.wait(ticket)
                        end = time.ticks_us()
                    rows.append((time.ticks_diff(submitted, start),
                                 time.ticks_diff(end, submitted), time.ticks_diff(end, start)))
                assert crc(frame) == input_crc
                assert raw_render_check(frame) == rendered_crc
                info = lcd.media_info()
                assert info["worker_core"] == CORE
                assert not info["job_active"] and not info["job_quarantined"]
                print("DRAW_BUFFER_TIMING", json.dumps({"core": CORE, "trial": trial,
                      "mode": mode, "fields": ("submit_us", "wait_us", "total_us"),
                      "rows": rows, "before": before, "info": info}))
                del rows, before, info
                print("DRAW_BUFFER_HEAP", json.dumps(heap()))
        del frame
finally:
    close(lcd)
    del lcd

if CASE == "benchmark":
    for cycle in range(6):
        before = heap()
        lcd = display.Display(worker_core=CORE)
        try:
            frame = pattern()
            ticket = lcd.write_async(frame, fit=True)
            frame.draw_rectangle(0, 0, 320, 240, color=(8, 8, 8), fill=True)
            del frame
            gc.collect()
            lcd.wait(ticket)
            info = lcd.media_info()
            assert not info["job_active"] and not info["job_quarantined"]
            del info
        finally:
            close(lcd)
            del lcd
        print("DRAW_BUFFER_LIFECYCLE", json.dumps({"cycle": cycle, "before": before,
              "after": heap()}))
        del before
    print("DRAW_BUFFER_PASS", CORE)
