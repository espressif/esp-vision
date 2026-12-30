# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Instrument UVC build copies. Record under the USB lock, print after unlocking."""
from pathlib import Path
import sys

HEADER = r"""
#include "py/runtime.h"
typedef struct {
    unsigned accepted, busy, retries, wait_us, submit_us, copy_us;
    unsigned starts, rejected, send_us, releases, hold_us, cancel, close, freed;
} uvc_metrics;
static uvc_metrics bench;
static unsigned start_us;
void ev_test_uvc_report(void)
{
    mp_usbd_lock();
    uvc_metrics b = bench;
    unsigned active = s_inflight != NULL;
    unsigned retained = s_frame_capacity;
    mp_usbd_unlock();
    mp_printf(MP_PYTHON_PRINTER, "UVC_STATS %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u\n",
              b.accepted, b.busy, b.retries, b.wait_us, b.submit_us, b.copy_us,
              b.starts, b.rejected, b.send_us, b.releases, b.hold_us, b.cancel, b.close, b.freed,
              active, retained);
}
"""


def change(src, token, new):
    if src.count(token) != 1:
        raise ValueError(f'expected a unique {token!r}')
    return src.replace(token, new)


def instrument(path):
    src = path.read_text()
    if path.name == 'py_uvc.c':
        token = 'esp_vision_uvc_reset();\n    return mp_const_none;'
        return change(src, token, 'esp_vision_uvc_reset();\n    extern void ev_test_uvc_report(void);\n'
                      '    ev_test_uvc_report();\n    return mp_const_none;')
    if path.name != 'uvc.c':
        raise ValueError(path)
    for token, before in (
        ('static void esp_vision_uvc_invalidate_publications', HEADER),
        ('free(s_frame);', 'if (s_frame) ++bench.freed;'),
        ('s_stream_started = false;\n    s_next_frame_us = 0;\n    s_logo_size = 0;', '++bench.close;'),
        ('s_inflight = NULL;', '++bench.releases; bench.hold_us += (unsigned)esp_timer_get_time() - start_us;'),
        ('tud_video_frame_xfer_complete_tagged_cb(ctl, stm, epoch, transfer_id);', '++bench.cancel;'),
        ('if (tud_video_n_frame_xfer_tagged', 'unsigned send_start = esp_timer_get_time();'),
        ('s_transfer_id = transfer_id;', '++bench.starts; start_us = send_start;'),
        ('const int64_t deadline = from_preview', 'unsigned submit_start = esp_timer_get_time();'),
        ('s_preview_handoff = true;', '++bench.retries; unsigned wait_start = esp_timer_get_time();'),
        ('memcpy(s_frame, jpeg, size);', 'unsigned copy_start = esp_timer_get_time();'),
        ('s_frame_size = size;', 'bench.copy_us += (unsigned)esp_timer_get_time() - copy_start; ++bench.accepted;'),
        ('if (handoff) {', 'bench.submit_us += (unsigned)esp_timer_get_time() - submit_start;'),
    ):
        src = change(src, token, before + '\n    ' + token)
    token = 's_next_frame_us = now + s_mode.interval_us;\n    }\n}'
    src = change(src, token, token[:-1] + 'else { ++bench.rejected; }\n'
                 '    bench.send_us += (unsigned)esp_timer_get_time() - send_start;\n}')
    token = 'vTaskDelay(1);\n        mp_usbd_lock();'
    src = change(src, token, token + '\n        bench.wait_us += (unsigned)esp_timer_get_time() - wait_start;')
    token = 'esp_timer_get_time() >= deadline) {'
    return change(src, token, token + '\n            ++bench.busy;')


if __name__ == '__main__':
    original, out = map(Path, sys.argv[1:])
    if original.resolve() == out.resolve():
        raise ValueError('use a build copy')
    out.write_text(instrument(original))
