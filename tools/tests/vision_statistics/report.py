# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Compare warm statistics samples, including native/firmware and before/after pairs."""
import argparse
from pathlib import Path
from statistics import median


def parse(path):
    rows, scans = {}, {}
    lines = path.read_text(errors='replace').splitlines()
    if lines.count('STAT_PASS') != 1 or any(s.startswith('STAT_FAIL') for s in lines):
        raise ValueError(f'incomplete run {path}')
    for line in lines:
        if line.startswith('SCAN '):
            fields = line.split()
            key = tuple(map(int, fields[1:4]))
            if key in scans or len(fields) != 6:
                raise ValueError(line)
            scans[key] = list(map(int, fields[4:]))
        if not line.startswith('STAT '):
            continue
        fields = line.split()
        key = tuple(map(int, fields[1:4]))
        if key in rows or len(fields) != 15:
            raise ValueError(line)
        times = [int(value) if value != '-' else None for value in fields[4:11]]
        if any(x is None or x < 0 for x in times[:1] + times[2:6]):
            raise ValueError(line)
        if times[6] is not None:
            if not 0 < times[1] <= times[0] or not 0 < times[6] <= times[5]:
                raise ValueError(line)
            times.append(times[5] - times[6])
        rows[key] = fields[11:], times
    if set(rows) != {(p, b, i) for p in range(4) for b in (256, 17) for i in range(-1, 5)}:
        raise ValueError(f'incomplete samples {path}')
    if scans:
        if scans.keys() != rows.keys():
            raise ValueError(f'incomplete stage trace {path}')
        for key, (fit, mapping) in scans.items():
            times = rows[key][1]
            if len(times) != 8 or not 0 < fit <= times[4] or not 0 < mapping <= times[7]:
                raise ValueError(f'invalid stage timing {path} {key}')
            times.extend([fit, mapping])
    return rows


def compare(paths):
    runs = [parse(path) for path in paths]
    for p in range(4):
        for b in (256, 17):
            for index, rows in enumerate(runs):
                for i in range(-1, 5):
                    if rows[p, b, i][0] != runs[0][p, b, -1][0]:
                        raise ValueError(f'{paths[index]} mismatch at {(p, b, i)}')
                print(paths[index].name, p, b, *(median(col) if None not in col else '-'
                      for col in zip(*(rows[p, b, i][1] for i in range(5)))))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', nargs='+', type=Path)
    compare(parser.parse_args().logs)
