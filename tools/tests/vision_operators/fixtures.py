# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Materialize the same grayscale fixtures for C and the RAM-only Python run."""
from pathlib import Path
import re
import sys

HERE = Path(__file__).resolve().parent
SOURCE = HERE.parent / 'vision_libs_s2'


def fixtures():
    qr = re.findall(r'"([01]{21})"', (SOURCE / 'qr_fixture.h').read_text().split("};")[0])
    assert len(qr) == 21
    tag = ['111111']
    for shift in (12, 8, 4, 0):
        tag.append('1' + format(((0x231b >> shift) ^ 15) & 15, '04b') + '1')
    tag.append('111111')
    code = (SOURCE / 'barcode_contract.c').read_text()
    digits = '4006381333931'
    left = re.findall(r'"([01]{7})"', code)
    assert len(left) == 20
    ean = '101' + ''.join(left[int(d) + offset] for d, offset in zip(digits[1:7], (0, 10, 0, 0, 10, 10)))
    ean += '01010' + ''.join(left[int(d)] for d in digits[7:]).translate(str.maketrans('01', '10')) + '101'
    return [(87, 87, 12, 12, 3, 3, qr), (80, 80, 16, 16, 8, 8, tag), (357, 64, 36, 4, 3, 56, [ean]),
            (160, 120, 12, 20, 10, 40, ['1111100011111'])]


if __name__ == '__main__':
    data = fixtures()
    target = Path(sys.argv[1])
    if target.suffix == '.h':
        with target.open('w') as stream:
            for w, h, x, y, dx, dy, rows in data:
                print(f'{{{w},{h},{x},{y},{dx},{dy},{len(rows[0])},"{"".join(rows)}"}},', file=stream)
    else:
        target.write_text('fixtures = ' + repr(data) + '\n' + (HERE / 'detection.py').read_text())
