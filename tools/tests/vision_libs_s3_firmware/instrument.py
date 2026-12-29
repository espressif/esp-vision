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


ROM = r'''
#include "esp_app_desc.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_cpu.h"
#if !CONFIG_IDF_TARGET_ESP32S3 || !CONFIG_ESP_CONSOLE_UART_DEFAULT
#error Select the S3 default UART console for reset diagnostics
#endif

// Use ROM output rather than the EV-MUX stream. No writes to persistent media.
static mp_obj_t py_s3_mark(mp_obj_t sequence) {
    const int seq = mp_obj_get_int(sequence);
    if (seq == -1) {
        const esp_app_desc_t *app = esp_app_get_description();
        char hash[65];
        for (int i = 0; i < 32; ++i) {
            const unsigned b = app->app_elf_sha256[i];
            hash[2*i] = "0123456789abcdef"[b>>4];
            hash[2*i+1] = "0123456789abcdef"[b&15];
        }
        hash[64] = 0;
        esp_rom_printf("\r\nS3PROBE elf=%s reset=%d\r\n", hash, (int)esp_reset_reason());
    } else {
        esp_rom_printf("S3MARK %d %u\r\n", seq, (unsigned)esp_cpu_get_cycle_count());
    }
    return mp_const_none;
}
'''


def instrument(dest, uart=False):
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
    for name, count in [('bitwise', 2), ('pixel', 5), ('morphology', 1), ('median', 1)]:
        change(PIE / (name + '_rows.S'), '    retw\n', COUNT, count)
    marker = 'static const mp_rom_map_elem_t globals_dict_table[] = {'
    api = API
    if uart:
        api = ROM + API.replace('    if (mode == 2)', """    if (n == 2) {
        if (mode == 4) return py_s3_mark(v[1]);
        mp_raise_ValueError(MP_ERROR_TEXT("invalid marker"));
    }
    if (mode == 2)""").replace('py_s3_ab_obj, 0, 1,', 'py_s3_ab_obj, 0, 2,')
    change('modules/py_image.c', marker, api + marker + '\n    {MP_ROM_QSTR(MP_QSTR__ab), MP_ROM_PTR(&py_s3_ab_obj)},')
    for path in changes:
        target = dest / path
        if target.resolve() != target or target.read_bytes() != (ROOT / path).read_bytes():
            raise ValueError(f'Use an unmodified checkout of the same revision for {path}')
    for path, text in changes.items():
        (dest / path).write_text(text)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('test_checkout', type=Path)
    parser.add_argument('--uart', action='store_true', help='enable S3 UART0 case markers on dedicated test builds')
    args = parser.parse_args()
    instrument(args.test_checkout.resolve(), args.uart)
