# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check paired native and firmware OCR logs and print warm P50/P95 in microseconds."""
import argparse
import math
from pathlib import Path


def read(path, firmware):
    lines = path.read_text(errors='replace').splitlines()
    if lines.count('OCR_PASS') != 1 or 'OCR_FAIL' in lines:
        raise ValueError(f'{path} must contain one successful run')
    rows = {}
    for line in lines:
        if not line.startswith('OCR '):
            continue
        fields = line.split()
        if len(fields) != (14 if firmware else 11):
            raise ValueError(line)
        key = tuple(map(int, fields[1:3]))
        start = 7 if firmware else 6
        timings = list(map(int, fields[3:start]))
        if key in rows or min(timings) < 0:
            raise ValueError(line)
        if firmware:
            timings.append(timings[1] + timings[2])
        pixels, logits, length, score, text = fields[start:start + 5]
        if (length != '276240' or text != ('.', '4553503332.')[key[0]]
                or not 0 <= float(score) <= 1 or (key[0] == 0 and float(score) != 0)):
            raise ValueError(line)
        rows[key] = (pixels, logits, text), float(score), timings
    if set(rows) != {(case, i) for case in (0, 1) for i in range(-1, 3)}:
        raise ValueError(f'incomplete sample set in {path}')
    return rows


def compare(native, firmware):
    a, b = read(native, False), read(firmware, True)
    for key in a:
        if (a[key][0] != b[key][0] or a[key][0] != a[key[0], -1][0]
                or abs(a[key][1] - b[key][1]) > 1e-4):
            raise ValueError(f'input, logits or CTC mismatch at {key}')
    for case in (0, 1):
        for rows, labels in ((a, ('draw', 'run_raw', 'run')),
                             (b, ('crop', 'predict', 'decode', 'recognize_ctc', 'predict+decode'))):
            for label, samples in zip(labels, zip(*(rows[case, i][2] for i in range(3)))):
                values = sorted(samples)
                print(case, label, *(values[math.ceil(len(values) * p) - 1] for p in (0.5, 0.95)))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('native', type=Path)
    parser.add_argument('firmware', type=Path)
    args = parser.parse_args()
    compare(args.native, args.firmware)
