# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Device acceptance/performance workload for synchronous and asynchronous LCD writes.

Run on the target firmware with the LCD enabled. The final source mutation is
validated by the logged checksums; use the separate capture workload for a
post-run host screenshot because this workload deinitializes the display.
"""

import errno
import display
import esp32
import gc
import image
import json
import time

FRAME_WIDTH = 160
FRAME_HEIGHT = 120
FRAME_COUNT = 12
TRIALS = 3
CPU_ITERATIONS = 6000

# RGB565-exact channel values make host-side screenshot checks deterministic.
PALETTE = (
    (248, 32, 16),
    (16, 248, 32),
    (24, 40, 248),
    (248, 224, 24),
    (224, 24, 240),
    (24, 232, 232),
    (248, 120, 24),
    (112, 40, 248),
    (40, 152, 48),
    (200, 200, 200),
    (248, 48, 120),
    (40, 80, 160),
)
MUTATION_COLOR = (8, 8, 8)
FINAL_SUBMITTED_COLOR = (248, 32, 16)
FINAL_MUTATED_COLOR = (8, 8, 8)


def _channels(pixel):
    if isinstance(pixel, tuple):
        return pixel
    return (pixel,)


def image_checksum(frame):
    """Sample a 9x7 grid; checksum work is identical in both benchmark modes."""
    value = 2166136261
    for gy in range(7):
        y = (frame.height() - 1) * gy // 6
        for gx in range(9):
            x = (frame.width() - 1) * gx // 8
            for channel in _channels(frame.get_pixel(x, y)):
                value = ((value ^ int(channel)) * 16777619) & 0xFFFFFFFF
    return value


def _fill_pattern(frame, index):
    color = PALETTE[index % len(PALETTE)]
    frame.draw_rectangle(0, 0, FRAME_WIDTH, FRAME_HEIGHT, color=color, fill=True)
    # Make every frame spatially distinctive as well as color-distinct.
    inset = 8 + (index % 4) * 6
    frame.draw_rectangle(
        inset,
        inset,
        FRAME_WIDTH - 2 * inset,
        FRAME_HEIGHT - 2 * inset,
        color=PALETTE[(index + 3) % len(PALETTE)],
        fill=True,
    )
    return color


def _mutate_source(frame):
    frame.draw_rectangle(0, 0, FRAME_WIDTH, FRAME_HEIGHT, color=MUTATION_COLOR, fill=True)


def _cpu_work():
    value = 0
    for index in range(CPU_ITERATIONS):
        value = (value + (index * 37) + (value >> 3)) & 0xFFFFFFFF
    return value


def _heap_metrics():
    regions = esp32.idf_heap_info(esp32.HEAP_DATA)
    largest_free_block = 0
    for region in regions:
        if int(region[2]) > largest_free_block:
            largest_free_block = int(region[2])
    return {
        "region_count": len(regions),
        "free_bytes": sum(int(region[1]) for region in regions),
        "largest_free_block": largest_free_block,
        "regions": [tuple(int(value) for value in region) for region in regions],
        "gc_free": gc.mem_free(),
    }


def _deinit_with_retry(device):
    busy_retries = 0
    while True:
        try:
            device.deinit()
            return busy_retries
        except OSError as error:
            if not error.args or error.args[0] != getattr(errno, "EBUSY", 16):
                raise
            busy_retries += 1
            if busy_retries > 200:
                raise AssertionError("display deinit did not finish after bounded BUSY retries")
            time.sleep_ms(1)


def run_lifecycle_stress():
    """Exercise repeated task/pool create and teardown with source GC in flight."""
    for cycle in range(4):
        gc.collect()
        before = _heap_metrics()
        device = display.Display()
        source = image.Image(FRAME_WIDTH, FRAME_HEIGHT, image.RGB565)
        _fill_pattern(source, cycle)
        ticket = device.write_async(source, fit=True)
        _mutate_source(source)
        del source
        gc.collect()
        device.wait(ticket)
        deinit_retries = _deinit_with_retry(device)
        device.deinit()
        del device
        gc.collect()
        after = _heap_metrics()
        print(
            "MEDIA_ASYNC_LIFECYCLE",
            json.dumps(
                {
                    "cycle": cycle,
                    "before": before,
                    "after": after,
                    "deinit_busy_retries": deinit_retries,
                }
            ),
        )


def test_core_rebind(lcd, info):
    current_core = int(info["configured_core"])
    target_core = 1 if current_core == 0 else 0
    source = image.Image(FRAME_WIDTH, FRAME_HEIGHT, image.RGB565)
    _fill_pattern(source, 5)
    ticket = lcd.write_async(source, fit=True)
    del source
    gc.collect()

    second_source = image.Image(FRAME_WIDTH, FRAME_HEIGHT, image.RGB565)
    busy_write_seen = False
    try:
        lcd.write_async(second_source, fit=True)
    except OSError as error:
        if not error.args or error.args[0] != getattr(errno, "EBUSY", 16):
            raise
        busy_write_seen = True
    assert busy_write_seen
    del second_source
    gc.collect()

    busy_seen = False
    try:
        lcd.set_worker_core(target_core)
    except OSError as error:
        if not error.args or error.args[0] != getattr(errno, "EBUSY", 16):
            raise
        busy_seen = True
    assert busy_seen

    lcd.wait(ticket)
    try:
        lcd.set_worker_core(target_core)
    except OSError as error:
        unsupported = (
            getattr(errno, "EINVAL", 22),
            getattr(errno, "ENOTSUP", -1),
            getattr(errno, "EOPNOTSUPP", -1),
        )
        if not error.args or error.args[0] not in unsupported:
            raise
        print(
            "MEDIA_ASYNC_CORE_UNSUPPORTED",
            json.dumps({"target_core": target_core, "errno": error.args[0]}),
        )
        return None
    rebound = lcd.media_info()
    assert int(rebound["configured_core"]) == target_core
    assert int(rebound["worker_core"]) == target_core
    print(
        "MEDIA_ASYNC_CORE_REBIND",
        json.dumps({"previous_core": current_core, "target_core": target_core, "info": rebound}),
    )
    return rebound


def run_trial(lcd, mode, trial):
    gc.collect()
    frame = image.Image(FRAME_WIDTH, FRAME_HEIGHT, image.RGB565)
    frame_checksums = 0
    durations = []
    timeout_retries = 0
    cpu_checksum = 0
    start = time.ticks_us()

    for index in range(FRAME_COUNT):
        _fill_pattern(frame, index)
        source_checksum = image_checksum(frame)
        frame_checksums = ((frame_checksums * 16777619) ^ source_checksum) & 0xFFFFFFFF
        write_start = time.ticks_us()

        if mode == "sync":
            lcd.write(frame, fit=True)
        else:
            ticket = lcd.write_async(frame, fit=True)

        # Keep source mutation and CPU work in the measured interval for both
        # paths. In async mode these run while the native worker may still be
        # reading its slot; the submitted image must remain pre-mutation.
        _mutate_source(frame)
        work_value = _cpu_work()
        cpu_checksum = ((cpu_checksum * 16777619) ^ (work_value + index)) & 0xFFFFFFFF

        if mode == "async":
            try:
                lcd.wait(ticket, timeout_ms=0)
            except OSError as error:
                if not error.args or error.args[0] != getattr(errno, "ETIMEDOUT", 110):
                    raise
                timeout_retries += 1
                lcd.wait(ticket)

        write_elapsed = time.ticks_diff(time.ticks_us(), write_start)

        durations.append(write_elapsed)

    total = time.ticks_diff(time.ticks_us(), start)
    durations.sort()
    record = {
        "mode": mode,
        "trial": trial,
        "configured_core": int(lcd.media_info()["configured_core"]),
        "worker_core": int(lcd.media_info()["worker_core"]),
        "frames": FRAME_COUNT,
        "total_us": total,
        "per_frame_p50_us": durations[len(durations) // 2],
        "per_frame_max_us": durations[-1],
        "timeout_retries": timeout_retries,
        "source_checksum": frame_checksums,
        "cpu_checksum": cpu_checksum,
        "gc_free": gc.mem_free(),
    }
    print("MEDIA_ASYNC_TRIAL", json.dumps(record))
    return record


def run_source_mutation_check(lcd):
    frame = image.Image(FRAME_WIDTH, FRAME_HEIGHT, image.RGB565)
    frame.draw_rectangle(
        0, 0, FRAME_WIDTH, FRAME_HEIGHT, color=FINAL_SUBMITTED_COLOR, fill=True
    )
    # Add a white inset so a host screen capture can distinguish the submitted
    # frame from the all-black source after the immediate mutation.
    frame.draw_rectangle(24, 20, 112, 80, color=(248, 248, 248), fill=True)
    submitted_checksum = image_checksum(frame)
    ticket = lcd.write_async(frame, fit=True)
    _mutate_source(frame)
    mutated_checksum = image_checksum(frame)
    lcd.wait(ticket)
    lcd.flush()
    print(
        "MEDIA_ASYNC_SOURCE_MUTATION",
        json.dumps(
            {
                "submitted_checksum": submitted_checksum,
                "mutated_checksum": mutated_checksum,
                "submitted_color": FINAL_SUBMITTED_COLOR,
                "submitted_inset": (248, 248, 248),
                "source_after_submit": FINAL_MUTATED_COLOR,
            }
        ),
    )


run_lifecycle_stress()

lcd = display.Display()
try:
    print(
        "MEDIA_ASYNC_DEVICE",
        json.dumps({"panel_width": lcd.width(), "panel_height": lcd.height()}),
    )
    lcd.clear()

    media_info = lcd.media_info()
    for key in (
        "configured_core",
        "worker_core",
        "task_stack_bytes",
        "stack_high_water_bytes",
        "task_priority",
        "frame_count",
        "frame_storage_bytes",
        "active_leases",
        "job_active",
        "job_quarantined",
    ):
        assert key in media_info
    assert media_info["stack_high_water_bytes"] >= 1024
    assert media_info["stack_high_water_bytes"] <= media_info["task_stack_bytes"]
    assert media_info["frame_count"] == 2
    assert media_info["worker_core"] == media_info["configured_core"]
    print("MEDIA_ASYNC_INFO", json.dumps(media_info))
    rebound_info = test_core_rebind(lcd, media_info)
    available_cores = [int(media_info["configured_core"])]
    if rebound_info is not None:
        available_cores.append(int(rebound_info["configured_core"]))

    for trial in range(TRIALS):
        for core in available_cores:
            current_info = lcd.media_info()
            if int(current_info["configured_core"]) != core:
                lcd.set_worker_core(core)
                current_info = lcd.media_info()
            assert int(current_info["configured_core"]) == core
            assert int(current_info["worker_core"]) == core

            results = {}
            modes = ("sync", "async") if (trial + core) % 2 == 0 else ("async", "sync")
            for mode in modes:
                results[mode] = run_trial(lcd, mode, trial)
            assert results["sync"]["source_checksum"] == results["async"]["source_checksum"]
            assert results["sync"]["cpu_checksum"] == results["async"]["cpu_checksum"]

    run_source_mutation_check(lcd)
    final_info = lcd.media_info()
    assert int(final_info["stack_high_water_bytes"]) >= 1024
    print("MEDIA_ASYNC_FINAL_INFO", json.dumps(final_info))
finally:
    _deinit_with_retry(lcd)

print("MEDIA_ASYNC_PASS")
