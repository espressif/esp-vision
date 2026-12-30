# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Require all warmups and timed samples to agree before reporting median microseconds."""
import argparse
from pathlib import Path
from statistics import median

CASES = {'SEARCH': {15: 4, 16: 4, 17: 4}, 'COLOR': {319: 4, 320: 4}, 'GEOM': {1: 5, 2: 5}, 'DETECT': {0: 2, 1: 2, 2: 2, 3: 2}, 'FILTER': {1: 10, 2: 4}, 'DRAW': {1: 10, 2: 10}}


def parse(path, group):
    lines = path.read_text(errors='replace').splitlines()
    if (sum(line in ('OP_PASS', group + '_PASS') for line in lines) != 1 or
            any(line.startswith(('OP_FAIL', group + '_FAIL')) for line in lines)):
        raise ValueError(f'expected one completed run in {path}')
    rows = {}
    for line in lines:
        if not line.startswith(group + ' '):
            continue
        _, fmt, case, sample, elapsed, checksum, *extra = line.split()
        key = int(fmt), int(case), int(sample)
        if key in rows or int(elapsed) < 0 or len(checksum) != 8 or len(extra) > 1:
            raise ValueError(line)
        rows[key] = int(checksum, 16), int(elapsed), int(extra[0]) if extra else None
    expected = {(fmt, case, i) for fmt, n in CASES[group].items() for case in range(n) for i in range(-1, 5)}
    if rows.keys() != expected:
        raise ValueError(f'{path} sample mismatch {expected ^ rows.keys()}')
    return rows


def compare(paths, group):
    runs = [parse(path, group) for path in paths]
    for fmt, n in CASES[group].items():
        for case in range(n):
            checksum = runs[0][fmt, case, -1][0]
            for path, rows in zip(paths, runs):
                for i in range(-1, 5):
                    if rows[fmt, case, i][0] != checksum:
                        raise ValueError(f'{path} CRC mismatch {fmt} {case} {i}')
            print(group, fmt, case, f'{checksum:08x}',
                  *(median(rows[fmt, case, i][1] for i in range(5)) for rows in runs))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('group', choices=CASES)
    parser.add_argument('logs', nargs='+', type=Path)
    args = parser.parse_args()
    compare(args.logs, args.group)
