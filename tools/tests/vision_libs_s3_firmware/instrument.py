# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Apply S3 measurement hooks to a disposable checkout before building it."""
import argparse
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
SRC = Path('components/esp_vision_libs/src')
PIE = SRC / 'backends/xtensa_pie'
# A single foreground caller. a8 and a9 are local to this register window.
# All instrumented leaf functions have void return type.
COUNT = """    movi a8, s3_ab_calls
    l32i a9, a8, 0
    addi a9, a9, 1
    s32i a9, a8, 0
    retw
"""
API = """
extern volatile unsigned s3_ab_calls;
extern int s3_ab_mode;

static mp_obj_t py_s3_ab(size_t n, const mp_obj_t *v) {
    if (!n) return mp_obj_new_int_from_uint(s3_ab_calls);
    int mode = mp_obj_get_int(v[0]);
    if (mode == 2) return MP_OBJ_NEW_SMALL_INT(s3_ab_calls != 0);
    if (mode != 0 && mode != 1 && mode != 3) mp_raise_ValueError(MP_ERROR_TEXT("invalid mode"));
    s3_ab_mode = mode;
    s3_ab_calls = 0;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(py_s3_ab_obj, 0, 1, py_s3_ab);
"""


def instrument(dest):
    if dest == ROOT or not (dest / '.git').exists():
        raise ValueError('Use a separate test checkout')
    changes = {}

    def change(path, old, new, count=1):
        path = Path(path)
        text = changes.get(path) or (ROOT / path).read_text()
        if text.count(old) != count:
            raise ValueError(f'unexpected source in {path}')
        changes[path] = text.replace(old, new)

    change(PIE / 'bitwise.c', 'bool evl_xtensa_pie_task_allowed(void)\n{',
           'volatile unsigned s3_ab_calls;\nint s3_ab_mode = 1;\n'
           'bool evl_xtensa_pie_task_allowed(void)\n{\n    if (!s3_ab_mode) return false;')
    change(SRC / 'image/image_filters.c', '    use_pie = evl_xtensa_pie_task_allowed();',
           '    extern int s3_ab_mode;\n    use_pie = s3_ab_mode == 3 && evl_xtensa_pie_task_allowed();')
    for name, count in [('bitwise', 2), ('pixel', 4), ('morphology', 1), ('median', 1)]:
        change(PIE / (name + '_rows.S'), '    retw\n', COUNT, count)
    marker = 'static const mp_rom_map_elem_t globals_dict_table[] = {'
    change('modules/py_image.c', marker, API + marker + '\n    {MP_ROM_QSTR(MP_QSTR__ab), MP_ROM_PTR(&py_s3_ab_obj)},')
    for path in changes:
        target = dest / path
        if target.resolve() != target or target.read_bytes() != (ROOT / path).read_bytes():
            raise ValueError(f'Use an unmodified checkout of the same revision for {path}')
    for path, text in changes.items():
        (dest / path).write_text(text)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('test_checkout', type=Path)
    instrument(parser.parse_args().test_checkout.resolve())
