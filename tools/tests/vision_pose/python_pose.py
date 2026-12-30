# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""P4X-EYE pose smoke test. Set MODEL to an existing board path before execution."""
import esp32
import espdl
import gc
import image
import time

MODEL = globals().get("MODEL", "/sdcard/models/espdet/yolo11n-pose/espdet_yolo11n_pose_160_160_coco.espdl")
RUNS = globals().get("RUNS", 3)


def resources(phase):
    gc.collect()
    print("VM", phase, gc.mem_free())
    for label, flag in (("internal", 1 << 11), ("psram", 1 << 10)):
        pools = esp32.idf_heap_info(esp32.HEAP_DATA | flag)
        print("HEAP", phase, label, sum(p[1] for p in pools), max(p[2] for p in pools), sum(p[3] for p in pools))


def require_error(kind, func, *args):
    try:
        func(*args)
    except kind:
        return
    raise AssertionError("expected exception")


def check_lifecycle(model, img, expected, original):
    assert model.get_execution_mode() == "single_core"
    require_error(ValueError, model.set_execution_mode, "auto\x00")
    require_error(TypeError, model.set_execution_mode, 1)
    if espdl.supports_execution_mode("auto"):
        model.set_execution_mode("auto")
        assert model.get_execution_mode() == "auto"
        model.set_execution_mode("single_core")
    else:
        require_error(NotImplementedError, model.set_execution_mode, "auto")
    calls = [0]

    def overwrite():
        if not calls[0]:
            img.clear()
            gc.collect()
            require_error(RuntimeError, model.detect, img)
            require_error(RuntimeError, model.detect_while, img, overwrite)
            require_error(RuntimeError, model.set_thresholds)
            require_error(RuntimeError, model.get_execution_mode)
            require_error(RuntimeError, model.set_execution_mode, "single_core")
            require_error(RuntimeError, model.deinit)
        calls[0] += 1

    def fail():
        raise ValueError("service")

    def interrupt():
        raise KeyboardInterrupt()

    require_error(TypeError, model.detect_while, img, None)
    require_error(TypeError, model.detect_while, None, fail)
    assert model.detect_while(img, overwrite) == expected and calls[0] > 0
    assert model.detect(img) != expected
    img.bytearray()[:] = original
    for error, callback in ((ValueError, fail), (KeyboardInterrupt, interrupt)):
        require_error(error, model.detect_while, img, callback)
        assert model.detect(img) == expected
        assert model.detect_while(img, lambda: None) == expected
    gray = image.Image(160, 120, image.GRAYSCALE, buffer=bytearray(160 * 120))
    assert model.detect_while(gray, lambda: None) == model.detect(gray)
    assert model.detect_while(img, lambda: None) == expected
    resources("recovered")
    print("RECOVERY", calls[0])


def measure(model, img, limit, expected, mode):
    # Allocate interval storage before starting the clock.
    intervals = [0] * 1024
    count = 0
    previous = 0
    busy = 0

    def service():
        nonlocal count, previous, busy
        now = time.ticks_us()
        if count:
            assert count <= len(intervals)
            intervals[count - 1] = time.ticks_diff(now, previous)
        previous = now
        count += 1
        if mode == "work":
            sum(range(1000))
        busy += time.ticks_diff(time.ticks_us(), now)

    for i in range(-1, RUNS):
        count = busy = 0
        start = time.ticks_us()
        if mode == "sync":
            result = model.detect(img)
        else:
            result = model.detect_while(img, service)
        elapsed = time.ticks_diff(time.ticks_us(), start)
        assert result == expected
        assert (mode == "sync") == (count == 0)
        print("POSE", limit, mode, i, len(result), elapsed, count, busy, *intervals[:max(count - 1, 0)])


def run_case(limit, score):
    original = bytes(range(256)) * 600 if not score else bytes(153600)
    pixels = bytearray(original)
    img = image.Image(320, 240, image.RGB565, buffer=pixels)
    model = espdl.YOLO11nPose(MODEL, score=score, nms=0.7, topk=limit)
    try:
        resources("loaded")
        expected = model.detect(img)
        for x, y, w, h, confidence, label, joints in expected:
            assert len(joints) == 17
            print("BOX", limit, x, y, w, h, confidence, label, *[v for point in joints for v in point])
        if limit == 3:
            assert len(expected) == 3
            check_lifecycle(model, img, expected, original)
        for mode in ("sync", "empty", "work"):
            measure(model, img, limit, expected, mode)
            resources(mode)
    finally:
        model.deinit()
    require_error(OSError, model.detect_while, img, lambda: None)


def check_capacity():
    # Larger than P4X-EYE PSRAM, but a valid result count. No job may be submitted.
    model = espdl.YOLO11nPose(MODEL, topk=1000000)
    img = image.Image(16, 16, image.GRAYSCALE, buffer=bytearray(256))

    def unexpected():
        raise AssertionError("service called after failed allocation")

    try:
        require_error(MemoryError, model.detect_while, img, unexpected)
    finally:
        model.deinit()
    print("CAPACITY_PASS")


resources("before")
check_capacity()
for case in ((5, 0.35), (1, 0), (3, 0)):
    run_case(*case)
    resources("after")
print("POSE_PASS")
