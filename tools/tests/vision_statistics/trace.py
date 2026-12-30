# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Time only the threshold scan and the grayscale LUT application in test builds."""
import sys
from pathlib import Path


def instrument(src):
    code = src.read_text()
    if src.name == 'stats.c':
        scope = 'bool imlib_get_regression('
        begin, end, metric = 'list_for_each(it, thresholds)', 'int w = blob_x2 - blob_x1;', 'regression_us'
    elif src.name == 'image_filters.c':
        scope = 'static esp_vision_libs_status_t gray8_histeq('
        begin, end, metric = ('for (size_t y = 0; y < height; ++y)',
                              'status = evl_workspace_restore(context, mark);', 'mapping_us')
    else:
        raise ValueError(src)
    start = code.index(begin, code.index(scope))
    stop = code.index(end, start)
    return ('#include "esp_timer.h"\nextern unsigned ' + metric + ';\n' + code[:start]
            + 'unsigned stage_start = esp_timer_get_time();\n' + code[start:stop]
            + metric + ' = (unsigned)esp_timer_get_time() - stage_start;\n' + code[stop:])


if __name__ == '__main__':
    original, output = map(Path, sys.argv[1:])
    if original.resolve() == output.resolve():
        raise ValueError('use a build copy')
    output.write_text(instrument(original))
