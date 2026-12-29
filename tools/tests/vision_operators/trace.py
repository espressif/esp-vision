# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Instrument build copies in the single-task operator test only."""
from pathlib import Path
import sys


def wrap(source, marker, index):
    if source.count(marker) != 1:
        raise ValueError(marker)
    return source.replace(marker, '{ unsigned t = esp_timer_get_time(); ' + marker +
                          f' op_us[{index}] += (unsigned)esp_timer_get_time() - t; }}')


def instrument(path):
    src = path.read_text()
    header = '#include "esp_timer.h"\nextern unsigned op_us[3];\n'
    if path.name == 'image_filters.c':
        token = 'gaussian_gray3(source, NULL, &smoothing, 4096, 0, scratch, destination);'
        src = wrap(src, token, 0)
        src = src.replace('const esp_vision_libs_gaussian_config_t smoothing =',
                          'memset(op_us, 0, 3 * sizeof(unsigned)); const esp_vision_libs_gaussian_config_t smoothing =')
        for op, index, expected in [('canny_gradient_row(', 1, 2), ('canny_edges_row(', 2, 1)]:
            calls = [line.strip() for line in src.splitlines() if line.strip().startswith(op)]
            if len(calls) != expected:
                raise ValueError(op)
            for call in calls:
                src = wrap(src, call, index)
        return header + src
    raise ValueError(path)


if __name__ == '__main__':
    source, target = map(Path, sys.argv[1:])
    if source.resolve() == target.resolve():
        raise ValueError('instrument a separate build copy')
    target.write_text(instrument(source))
