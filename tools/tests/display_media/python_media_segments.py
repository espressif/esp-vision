# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Measure public API boundaries without changing firmware or logging hot paths.

Set VISION_TEST_MODEL_DIR, VISION_TEST_WORKER_CORE and VISION_SEGMENT_CASE
(static/camera) before execution. Camera comparisons use live, different inputs;
only static trials require identical inference CRCs. Timings include Python call
overhead. submit_us includes rendering and enqueue, not just queue submission;
predict_us includes preprocessing, inference and result conversion, not graph
execution alone. wait_us is residual wait/acknowledgement, not DMA duration.
"""

import binascii
import display
import errno
import espdl
import gc
import image
import json
import time

CORE = globals().get("VISION_TEST_WORKER_CORE", 0)
CASE = globals().get("VISION_SEGMENT_CASE", "static")
MODEL = globals().get("VISION_TEST_MODEL", globals().get("VISION_TEST_MODEL_DIR", "/flash/models") + "/pedestrian.espdl")
FRAMES = 6
TRIALS = 3
FIELDS = ("capture_us", "prepare_us", "predict_us", "overlay_us", "submit_us", "wait_us", "frame_us")
assert CORE in (0, 1) and CASE in ("static", "camera")


def signature(outputs):
    return tuple((name, binascii.crc32(outputs[name][4]) & 0xFFFFFFFF)
                 for name in sorted(outputs))


def fill(frame, index):
    colors = ((248, 32, 16), (16, 248, 32), (24, 40, 248))
    frame.draw_rectangle(0, 0, 320, 240, color=colors[index % 3], fill=True)
    frame.draw_rectangle(32, 24, 256, 192, color=colors[(index + 1) % 3], fill=True)


def cleanup(lcd):
    for attempt in range(201):
        try:
            lcd.deinit()
            return
        except OSError as error:
            if not error.args or error.args[0] != errno.EBUSY or attempt == 200:
                raise
            time.sleep_ms(1)


def run_static(lcd, model, frame, mode, trial):
    rows = []
    signatures = []
    gc.collect()
    for index in range(FRAMES):
        begin = time.ticks_us()
        fill(frame, index)
        ready = time.ticks_us()
        submit = wait = predict = 0
        if mode != "predict_only":
            ticket = lcd.write_async(frame, fit=True)
            submitted = time.ticks_us()
            submit = time.ticks_diff(submitted, ready)
            if mode != "overlapped":
                lcd.wait(ticket)
                wait = time.ticks_diff(time.ticks_us(), submitted)
        if mode != "display_only":
            start = time.ticks_us()
            outputs = model.predict(frame)
            predict = time.ticks_diff(time.ticks_us(), start)
        if mode == "overlapped":
            start = time.ticks_us()
            lcd.wait(ticket)
            wait = time.ticks_diff(time.ticks_us(), start)
        end = time.ticks_us()
        rows.append((0, time.ticks_diff(ready, begin), predict, 0,
                     submit, wait, time.ticks_diff(end, begin)))
        # Verification and logging are excluded from frame_us in every mode.
        if mode != "display_only":
            signatures.append(signature(outputs))
            del outputs
    print("MEDIA_SEGMENTS", json.dumps({"case": CASE, "core": CORE, "mode": mode,
          "trial": trial, "fields": FIELDS, "rows": rows, "crc": signatures}))
    return signatures


def run_camera(lcd, model, mode, trial):
    import sensor
    rows = []
    counts = []
    ticket = None
    gc.collect()
    batch_start = time.ticks_us()
    for index in range(FRAMES):
        begin = time.ticks_us()
        frame = sensor.snapshot()
        captured = time.ticks_us()
        detections = model.detect(frame)
        predicted = time.ticks_us()
        for x, y, width, height, score, category in detections:
            frame.draw_rectangle(x, y, width, height, color=(255, 0, 0))
        drawn = time.ticks_us()
        wait = 0
        if ticket is not None:
            lcd.wait(ticket)
            wait = time.ticks_diff(time.ticks_us(), drawn)
        start = time.ticks_us()
        ticket = lcd.write_async(frame, fit=True)
        submitted = time.ticks_us()
        if mode == "serialized":
            lcd.wait(ticket)
            wait += time.ticks_diff(time.ticks_us(), submitted)
            ticket = None
        end = time.ticks_us()
        rows.append((time.ticks_diff(captured, begin), 0,
                     time.ticks_diff(predicted, captured), time.ticks_diff(drawn, predicted),
                     time.ticks_diff(submitted, start), wait, time.ticks_diff(end, begin)))
        counts.append(len(detections))
    drain_start = time.ticks_us()
    if ticket is not None:
        lcd.wait(ticket)
    end = time.ticks_us()
    print("MEDIA_SEGMENTS", json.dumps({"case": CASE, "core": CORE, "mode": mode,
          "trial": trial, "fields": FIELDS, "rows": rows, "detections": counts,
          "tail_wait_us": time.ticks_diff(end, drain_start),
          "batch_us": time.ticks_diff(end, batch_start)}))


lcd = display.Display(worker_core=CORE)
model = None
try:
    if CASE == "static":
        model = espdl.Model(MODEL, mean=0, std=255, letterbox=False)
        frame = image.Image(320, 240, image.RGB565)
        fill(frame, 0)
        model.predict(frame)
        lcd.write(frame, fit=True)
        modes = ("display_only", "predict_only", "serialized", "overlapped")
        for trial in range(TRIALS):
            reference = None
            order = modes if trial % 2 == 0 else ("overlapped", "serialized", "predict_only", "display_only")
            for mode in order:
                result = run_static(lcd, model, frame, mode, trial)
                if result:
                    if reference is None:
                        reference = result
                    else:
                        assert result == reference
    else:
        import sensor
        sensor.reset()
        sensor.set_pixformat(sensor.RGB565)
        sensor.set_framesize(sensor.QVGA)
        sensor.skip_frames(n=3)
        model = espdl.PedestrianDetect(MODEL)
        frame = sensor.snapshot()
        model.detect(frame)
        lcd.write(frame, fit=True)
        for trial in range(TRIALS):
            modes = ("serialized", "overlapped") if trial % 2 == 0 else ("overlapped", "serialized")
            for mode in modes:
                run_camera(lcd, model, mode, trial)
    info = lcd.media_info()
    assert info["configured_core"] == CORE and info["worker_core"] == CORE
    assert not info["job_active"] and not info["job_quarantined"]
    print("MEDIA_SEGMENTS_INFO", json.dumps(info))
finally:
    try:
        if model is not None:
            model.deinit()
    finally:
        cleanup(lcd)

print("MEDIA_SEGMENTS_PASS", CASE, CORE)
