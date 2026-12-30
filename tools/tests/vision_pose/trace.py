# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Instrument a test build without changing the Libs or ESP-DL checkout."""
from pathlib import Path
import sys


def replace(source, marker, replacement):
    if source.count(marker) != 1:
        raise ValueError(f"expected exactly one {marker!r}")
    return source.replace(marker, replacement)


def instrument(path):
    source = path.read_text()
    if path.name == "dl_module_base.cpp":
        return 'extern "C" void pose_dispatch();\n' + replace(
            source, "op->forward_args(task_args);", "pose_dispatch(); op->forward_args(task_args);")
    if path.name == "pose_worker.cpp":
        return worker(source)
    if path.name == "py_espdl.cpp":
        return binding(source)
    if path.name != "pose.cpp":
        raise ValueError(path)
    for index, marker in enumerate((
        "status = model->backend->evl_model_backend::image(model, image);",
        "status = model->backend->run(model->execution_mode);",
        "status = evl_candidates(",
        "model->task_family = saved_family;",
    )):
        source = replace(source, marker, f"pose_stage({index}); " + marker)
    return 'extern "C" void pose_stage(int);\n' + source


def worker(source):
    for index, marker in enumerate((
        "std::memcpy(pixels, job->image.data, job->image.size_bytes);",
        "job->image.data = pixels;",
        "job->status = esp_vision_libs_pose_task_run(",
        "pending.store(nullptr, std::memory_order_release);",
    ), start=4):
        source = replace(source, marker, f"pose_stage({index}); " + marker)
    return 'extern "C" void pose_stage(int);\n' + source


def binding(source):
    source = replace(source, "    while (esp_vision_pose_pending()) {\n        mp_handle_pending(MP_HANDLE_PENDING_CALLBACKS_AND_EXCEPTIONS);",
                     "    pose_stage(8);\n    while (esp_vision_pose_pending()) {\n        mp_handle_pending(MP_HANDLE_PENDING_CALLBACKS_AND_EXCEPTIONS);")
    source = replace(source, "    py_libs_check(job.status);", "    pose_stage(9); py_libs_check(job.status);")
    source = replace(source, "    append_poses(results, job.poses, job.points);",
                     "    append_poses(results, job.poses, job.points); pose_print(true);")
    source = replace(source, "        append_poses(results, poses, points);",
                     "        pose_stage(9); append_poses(results, poses, points); pose_print(false);")
    return replace(source, "static void append_poses(", r"""
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
static int64_t stamp[10];
static unsigned core, remaining;
extern "C" void pose_stage(int index)
{
    stamp[index] = esp_timer_get_time();
    if (index == 0) {
        core = xPortGetCoreID();
    } else if (index == 3) {
        remaining = uxTaskGetStackHighWaterMark(nullptr);
    }
}

static void pose_print(bool serviced)
{
    unsigned boxing = esp_timer_get_time() - stamp[9];
    mp_printf(MP_PYTHON_PRINTER, "TRACE %u %u %u %u %u %u %u %u %u %u %u %u\n",
              unsigned(serviced), unsigned(xPortGetCoreID()), core, remaining,
              unsigned(uxTaskGetStackHighWaterMark(nullptr)), unsigned(stamp[1] - stamp[0]),
              unsigned(stamp[2] - stamp[1]), unsigned(stamp[3] - stamp[2]),
              serviced ? unsigned(stamp[5] - stamp[4]) : 0,
              serviced ? unsigned(stamp[7] - stamp[6]) : 0,
              serviced ? unsigned(stamp[9] - stamp[8]) : 0, boxing);
}

static void append_poses(""")


if __name__ == "__main__":
    original, output = map(Path, sys.argv[1:])
    if original.resolve() == output.resolve():
        raise ValueError("use a separate output file")
    output.write_text(instrument(original))
