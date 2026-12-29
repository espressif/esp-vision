# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Generate a RAM-only MicroPython workload from the maintained PP-OCRv6 example."""
import argparse
import ast
import base64
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
EXAMPLE = ROOT / 'example/03-Machine-Learning/00-ESP-DL/pp_ocr_v6.py'


def trace_decoder(src):
    for marker, extra in (
        ('    for step in range(time_steps):', '    scoring = 0'),
        ('        exp_sum = 0.0', '        begin = time.ticks_us()'),
        ('        emitted += 1', '        scoring += time.ticks_diff(time.ticks_us(), begin)'),
        ('    return "".join(text)', '    print("SCORE", scoring)'),
    ):
        if src.count(marker) != 1:
            raise ValueError(marker)
        src = src.replace(marker, extra + '\n' + marker)
    return src


def prepare(model, trace=False):
    src = EXAMPLE.read_text()
    functions = {'first_dict_value', 'signed_int8', 'charset_char', 'dl_scale', 'decode_recognition'}
    statements = ['import binascii, esp32, espdl, gc, image, math, time', f'MODEL = {model!r}']
    for node in ast.parse(src).body:
        if (isinstance(node, ast.FunctionDef) and node.name in functions
                or isinstance(node, ast.Assign) and isinstance(node.targets[0], ast.Name)
                and node.targets[0].id in ('DATA_TYPE_INT8', 'CHARSET_RECORD_SIZE')):
            code = ast.get_source_segment(src, node)
            if trace and getattr(node, 'name', '') == 'decode_recognition':
                code = trace_decoder(code)
            statements.append(code)
        if isinstance(node, ast.ClassDef) and node.name == 'PPOCRRecognizer':
            statements.append('class PreparedLine:')
            for method in node.body:
                if isinstance(method, ast.FunctionDef) and method.name in ('_prepare_input', 'recognize_box'):
                    statements.append('    ' + ast.get_source_segment(src, method))
    data = (ROOT / 'models/pp_ocr_v6/pp_ocr_v6_charset.dat').read_bytes()
    statements.append(f'CHARSET = binascii.a2b_base64({base64.b64encode(data)!r})')
    statements.append(Path(__file__).with_name('python_ocr.py').read_text())
    return '\n'.join(statements)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('model', help='Path to pp_ocr_v6_rec_s8.espdl on device')
    parser.add_argument('--trace', action='store_true', help='Measure Python scoring separately')
    args = parser.parse_args()
    print(prepare(args.model, args.trace))
