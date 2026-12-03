# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""The Mosaico media and DVP acceptance workload, loaded into the device RAM."""

import binascii
import display
import esp32
import espdl
import gc
import hashlib
import json
import lcd_touch
import sensor
import time
import uvc


DURATION_MS = 190000  # Reserve startup time for a full 180 seconds of host decoding.
CORNERS = ("top-left", "top-right", "bottom-right", "bottom-left")
PREFIX = "EV_MOSAICO "
lcd = detector = touch = None
camera_open = False
model_path = None


def emit(event, **values):
    values["event"] = event
    print(PREFIX + json.dumps(values))


def heaps():
    result = {"python": [gc.mem_free(), gc.mem_alloc()]}
    for name, capability in (("internal", 2052), ("psram", 1028), ("internal_dma", 2060)):
        regions = esp32.idf_heap_info(capability)
        result[name] = [sum(row[1] for row in regions), max([row[2] for row in regions] or [0])]
    return result


def start_camera():
    global camera_open
    camera_open = True
    sensor.reset()
    sensor.set_pixformat(sensor.RGB565)
    sensor.set_framesize(sensor.QVGA)


def stop_camera():
    global camera_open
    if camera_open:
        sensor.shutdown()
        camera_open = False


def snapshot():
    frame = sensor.snapshot()
    assert (frame.width(), frame.height()) == (240, 320)
    return frame


def hash_inputs(path, app_size):
    # Inspect only the selected ordinary factory application and resident model.
    running = esp32.Partition(esp32.Partition.RUNNING)
    _, _, offset, size, label, _ = running.info()
    assert offset == 0x10000 and label == "factory" and 0 < app_size <= size
    buf = bytearray(4096)
    part = hashlib.sha256()
    for block in range((app_size + len(buf) - 1) // len(buf)):
        running.readblocks(block, buf)
        use = min(len(buf), app_size - block * len(buf))
        part.update(memoryview(buf)[:use])
    model = hashlib.sha256()
    with open(path, "rb") as source:
        while True:
            count = source.readinto(buf)
            if not count:
                break
            model.update(memoryview(buf)[:count])
    emit("inputs", offset=offset, app=binascii.hexlify(part.digest()).decode(),
         model=binascii.hexlify(model.digest()).decode())


def open_model():
    global detector
    before = heaps()
    start = time.ticks_us()
    detector = espdl.ESPDet(model_path, score=0.5, nms=0.7)
    emit("model_loaded", us=time.ticks_diff(time.ticks_us(), start), before=before, after=heaps())


def check_inference(frame):
    results = detector.detect(frame)
    assert isinstance(results, list)
    for x, y, w, h, score, category in results:
        assert w > 0 and h > 0 and x < 240 and y < 320 and x + w > 0 and y + h > 0 and 0 <= score <= 1


def prepare(path):
    global lcd, touch, model_path
    model_path = path
    lcd = display.Display()
    start_camera()
    frame = snapshot()
    lcd.write(frame)
    open_model()
    check_inference(frame)
    touch = lcd_touch.Touch()
    emit("media_ready", heaps=heaps())


def reload_model():
    global detector
    if detector is not None:
        detector.deinit()
        detector = None
    gc.collect()
    open_model()
    check_inference(snapshot())
    emit("model_reopened", heaps=heaps())


def corner_match(index, x, y):
    # Physical display coordinates and a generous 120-pixel corner zone.
    return (0 <= x < 480 and 0 <= y < 480
            and (x < 120 if index in (0, 3) else x >= 360)
            and (y < 120 if index in (0, 1) else y >= 360))


def run_media():
    uvc.bind("preview")
    start = time.ticks_ms()
    next_window = 10000
    next_reload = 60000
    next_lcd = next_uvc = next_infer = next_jpeg = 0
    frames = jpeg_checks = lcd_writes = publications = inferences = corner = 0
    accept_touch = False
    emit("media_start", duration=DURATION_MS, heaps=heaps())
    emit("touch_prompt", corner=CORNERS[corner])
    while time.ticks_diff(time.ticks_ms(), start) < DURATION_MS:
        now = time.ticks_diff(time.ticks_ms(), start)
        if now >= next_reload:
            reload_model()
            next_reload += 60000
        frame = snapshot()
        frames += 1
        if now >= next_jpeg:
            scaled = frame.copy(x_scale=0.5, y_scale=0.5)
            assert (scaled.width(), scaled.height()) == (120, 160)
            scaled.mean(1)
            encoded = scaled.compress(quality=60).bytearray()
            assert encoded[:2] == b"\xff\xd8" and encoded[-2:] == b"\xff\xd9"
            del scaled, encoded
            jpeg_checks += 1
            next_jpeg = now + 2000
        if now >= next_infer:
            check_inference(frame)
            inferences += 1
            next_infer = now + 1000
        if now >= next_lcd:
            lcd.write(frame)
            lcd_writes += 1
            next_lcd = now + 250
        if now >= next_uvc:
            frame.flush()
            publications += 1
            next_uvc = now + 100
        del frame

        if corner < len(CORNERS):
            touches = touch.read()
            if not touches:
                accept_touch = True
            elif accept_touch:
                accept_touch = False
                for x, y in touches:
                    if corner_match(corner, x, y):
                        emit("touch", corner=CORNERS[corner], x=x, y=y)
                        corner += 1
                        if corner < len(CORNERS):
                            emit("touch_prompt", corner=CORNERS[corner])
                        break
                else:
                    emit("unexpected_touch", expected=CORNERS[corner], points=touches)
        if now >= next_window:
            emit("window", elapsed=now, frames=frames, jpeg=jpeg_checks, lcd=lcd_writes,
                 uvc=publications, inference=inferences, heaps=heaps())
            next_window += 10000
    emit("media_done", elapsed=time.ticks_diff(time.ticks_ms(), start),
         frames=frames, jpeg=jpeg_checks, lcd=lcd_writes, uvc=publications,
         inference=inferences, corners=corner, heaps=heaps())


def camera_sample(mode):
    gc.collect()
    emit("camera_probe", phase=mode, heaps=heaps())
    try:
        start_camera()
        began = time.ticks_ms()
        for _ in range(36):
            frame = snapshot()
        elapsed = time.ticks_diff(time.ticks_ms(), began)
        del frame
        emit("camera_sample", phase=mode, frames=36, elapsed=elapsed, heaps=heaps())
    finally:
        stop_camera()
        gc.collect()


def run_pressure(pressure_bytes):
    # The original Mosaico reproduction warms the allocator for 12 camera lifetimes.
    for _ in range(12):
        try:
            start_camera()
            frame = snapshot()
            del frame
        finally:
            stop_camera()
            gc.collect()
    camera_sample("baseline")
    held = bytearray(pressure_bytes)
    try:
        camera_sample("pressured")
    finally:
        del held
        gc.collect()
    camera_sample("recovered")
    emit("pressure_done", heldBytes=pressure_bytes, heaps=heaps())


def cleanup():
    global lcd, detector, touch
    try:
        uvc.reset()
    finally:
        try:
            if detector is not None:
                detector.deinit()
                detector = None
        finally:
            try:
                stop_camera()
            finally:
                try:
                    if touch is not None:
                        touch.deinit()
                        touch = None
                finally:
                    if lcd is not None:
                        lcd.deinit()
                        lcd = None
    gc.collect()
    emit("released", heaps=heaps())
