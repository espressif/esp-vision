# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Compare synchronous and asynchronous LCD writes paired with ESP-DL inference."""

import errno
import binascii
import display
import espdl
import gc
import image
import json
import time

MODEL_DIR = globals().get("VISION_TEST_MODEL_DIR", "/flash/models")
MODEL_PATH = globals().get("VISION_TEST_MODEL", MODEL_DIR + "/pedestrian.espdl")
FRAME_WIDTH = 320
FRAME_HEIGHT = 240
FRAMES_PER_TRIAL = globals().get("VISION_TEST_FRAMES", 20)
TRIALS = globals().get("VISION_TEST_TRIALS", 3)
assert FRAMES_PER_TRIAL > 0 and TRIALS > 0
PALETTE = (
    (248, 32, 16),
    (16, 248, 32),
    (24, 40, 248),
    (248, 224, 24),
    (224, 24, 240),
    (24, 232, 232),
)


def fill_frame(frame, index):
    color = PALETTE[index % len(PALETTE)]
    frame.draw_rectangle(0, 0, FRAME_WIDTH, FRAME_HEIGHT, color=color, fill=True)
    inset = 12 + (index % 3) * 12
    frame.draw_rectangle(
        inset,
        inset,
        FRAME_WIDTH - 2 * inset,
        FRAME_HEIGHT - 2 * inset,
        color=PALETTE[(index + 2) % len(PALETTE)],
        fill=True,
    )


def output_crc_map(outputs):
    result = []
    for name in sorted(outputs):
        item = outputs[name]
        assert len(item) == 5
        result.append((name, binascii.crc32(item[4]) & 0xFFFFFFFF, len(item[4])))
    return tuple(result)


def deinit_display_with_retry(device):
    retries = 0
    while True:
        try:
            device.deinit()
            return
        except OSError as error:
            if not error.args or error.args[0] != getattr(errno, "EBUSY", 16):
                raise
            retries += 1
            if retries > 200:
                raise AssertionError("display deinit did not finish after bounded BUSY retries")
            time.sleep_ms(1)


def run_trial(lcd, model, mode, trial):
    gc.collect()
    frame = image.Image(FRAME_WIDTH, FRAME_HEIGHT, image.RGB565)
    signatures = []
    durations = []
    submits = []
    predicts = []
    waits = []
    total_start = time.ticks_us()
    for index in range(FRAMES_PER_TRIAL):
        fill_frame(frame, index)
        frame_start = time.ticks_us()
        if mode == "sync":
            lcd.write(frame, fit=True)
            ticket = None
        else:
            ticket = lcd.write_async(frame, fit=True)
        submitted = time.ticks_us()
        outputs = model.predict(frame)
        predicted = time.ticks_us()
        if ticket is not None:
            try:
                lcd.wait(ticket, timeout_ms=0)
            except OSError as error:
                if not error.args or error.args[0] != getattr(errno, "ETIMEDOUT", 110):
                    raise
                lcd.wait(ticket)
        done = time.ticks_us()
        submits.append(time.ticks_diff(submitted, frame_start))
        predicts.append(time.ticks_diff(predicted, submitted))
        waits.append(time.ticks_diff(done, predicted) if ticket is not None else 0)
        durations.append(time.ticks_diff(done, frame_start))
        signatures.append(output_crc_map(outputs))
        del outputs
    total_us = time.ticks_diff(time.ticks_us(), total_start)
    def percentiles(values):
        values.sort()
        return [values[(len(values) * p + 99) // 100 - 1] for p in (50, 95)]

    # FPS includes input generation, CRC checks and the last completion.
    # Segment measurements exclude input generation and CRC checks.
    info = lcd.media_info()
    assert not info["job_active"] and not info["job_quarantined"]
    result = {
        "mode": mode,
        "trial": trial,
        "frames": FRAMES_PER_TRIAL,
        "total_us": total_us,
        "execution": model.get_execution_mode(),
        "fps": FRAMES_PER_TRIAL * 1000000 / total_us,
        "submit_p50_p95_us": percentiles(submits),
        "predict_p50_p95_us": percentiles(predicts),
        "wait_p50_p95_us": percentiles(waits),
        "frame_p50_p95_us": percentiles(durations),
        "media": info,
        "per_frame_max_us": durations[-1],
        "tensor_crc32": signatures,
        "gc_free": gc.mem_free(),
    }
    print("MEDIA_INFERENCE_TRIAL", json.dumps(result))
    return result


lcd = display.Display(worker_core=globals().get("VISION_TEST_WORKER_CORE", 0))
model = None
try:
    model = espdl.Model(MODEL_PATH, letterbox=False)
    assert model.get_execution_mode() == "single_core"
    modes = ["single_core"]
    if espdl.supports_execution_mode("auto"):
        modes.append("auto")
    else:
        try:
            model.set_execution_mode("auto")
        except NotImplementedError:
            assert model.get_execution_mode() == "single_core"
        else:
            raise AssertionError("unsupported AUTO accepted")
    reference = None
    for trial in range(TRIALS):
        if trial:
            modes.reverse()
        for execution in modes:
            model.set_execution_mode(execution)
            assert model.get_execution_mode() == execution
            frame = image.Image(FRAME_WIDTH, FRAME_HEIGHT, image.RGB565)
            frame.clear()
            model.predict(frame)
            del frame
            for mode in (("sync", "async") if trial % 2 == 0 else ("async", "sync")):
                result = run_trial(lcd, model, mode, trial)
                if reference is None:
                    reference = result["tensor_crc32"]
                assert result["tensor_crc32"] == reference
                del result

    info = lcd.media_info()
    assert int(info["stack_high_water_bytes"]) >= 1024
    print("MEDIA_INFERENCE_INFO", json.dumps(info))
finally:
    try:
        if model is not None:
            model.deinit()
            model.deinit()
    finally:
        deinit_display_with_retry(lcd)

print("MEDIA_INFERENCE_ASYNC_PASS")
