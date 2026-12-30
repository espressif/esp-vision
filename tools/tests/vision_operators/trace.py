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
    if path.name in ('image_features.c', 'barcode.cpp'):
        if path.name == 'image_features.c':
            for prefix in ('imlib_find_qrcodes(', 'imlib_find_apriltags(', 'imlib_find_rects('):
                call, = [s.strip() for s in src.splitlines() if s.strip().startswith(prefix)]
                src = wrap(src, call, 1)
            stages = [('image_t image = borrow ?', 0)]
        else:
            stages = [('const uint8_t *gray;', 0), ('const auto barcodes = ZXing::ReadBarcodes', 1)]
        for marker, index in stages + [('reservation->allocate(', 2)]:
            if src.count(marker) != 1:
                raise ValueError(marker)
            start = src.rindex('\n', 0, src.index(marker)) + 1
            stop = (src.index('ZXing::ImageView view(') if marker == 'const uint8_t *gray;'
                    else src.index(';', src.index(marker)) + 1)
            src = (src[:start] + f'unsigned op_t{index} = esp_timer_get_time();\n' + src[start:stop] +
                   f'\n op_us[{index}] += (unsigned)esp_timer_get_time() - op_t{index};\n' + src[stop:])
        return header + src
    if path.name == 'image_template.c':
        marker = 'dot = evl_pie_template_dot_u8('
        if src.count(marker) != 1:
            raise ValueError(marker)
        return 'unsigned test_dot_calls;\n' + src.replace(marker, '++test_dot_calls; ' + marker)
    if path.name == 'py_image.c':
        begin = src.index('static mp_obj_t py_image_find_template(')
        start = src.index('fb_alloc_mark();', begin)
        end = src.index('if (corr > arg_thresh)', start)
        src = (src[:start] + 'extern unsigned test_dot_calls; test_dot_calls = 0;\n' +
               'unsigned t_dot = esp_timer_get_time();\n' + src[start:end] +
               'unsigned elapsed_dot = (unsigned)esp_timer_get_time() - t_dot;\n' +
               'mp_printf(MP_PYTHON_PRINTER, "TEMPLATE %u %u\\n", test_dot_calls, elapsed_dot);\n' + src[end:])
        for kind, name in enumerate(('qrcodes', 'apriltags', 'barcodes', 'rectangles')):
            start = src.index('const esp_vision_libs_status_t status = esp_vision_libs_find_' + name + '_with_allocator(')
            box = src.index('mp_obj_list_t *objects_list =', start)
            end = src.index('return objects_list;', box)
            src = (src[:start] + 'unsigned t0 = esp_timer_get_time();\n    ' + src[start:box] +
                   'unsigned t1 = esp_timer_get_time();\n    ' + src[box:end] +
                   'unsigned t2 = esp_timer_get_time();\n    ' +
                   f'mp_printf(MP_PYTHON_PRINTER, "BOX {kind} %u %u\\n", t1 - t0, t2 - t1);\n    ' + src[end:])
        return '#include "esp_timer.h"\n' + src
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
