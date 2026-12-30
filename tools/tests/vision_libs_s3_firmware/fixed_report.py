# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check fixed-address production runs and report cold, P50 and P95 microseconds."""
import argparse
import json
from pathlib import Path

import device
import reference


def read(path):
    lines = path.read_text(errors='replace').splitlines()
    header, = [line.split() for line in lines if line.startswith('S3BEGIN ')]
    end, = [line.split() for line in lines if line.startswith('S3END ')]
    n = int(header[3])
    if header[4:] != ['0', '0'] or n < 1 or end[1:3] != ['4', '0']:
        raise ValueError(f'Unexpected mode or incomplete suite in {path}')
    cases = {device.label(case): case for case in device.cases() if device.label(case) in device.FOCUS}
    results = {}
    for line in lines:
        if not line.startswith('S3AB '):
            continue
        row = json.loads(line[5:])
        name = row['name']
        case = cases.pop(name)
        offset = 2 if case[2] == 'offset' else 0
        rhs = 0 if case[1] == 'binary' else row['src'] - offset + 16640
        if (row['src'] % 32768 != 16 + offset or row['rhs'] != rhs or
                not all(row[k] for k in ('exact', 'guard', 'inputs')) or
                (row['sha'], row['length']) != reference.signature(case)):
            raise ValueError(name)
        samples, = row['us']
        if len(samples) != n or min(samples) < 0:
            raise ValueError(name)
        samples.sort()
        results[name] = (row['src'], row['rhs'], row['first'][0], samples[(n - 1) // 2], samples[(95 * n - 1) // 100])
    if cases or len(results) != len(device.FOCUS):
        raise ValueError('Missing samples')
    return header[1:4], results


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', type=Path, nargs='+')
    runs = [read(path) for path in parser.parse_args().logs]
    if len({tuple(header[1:]) for header, _ in runs}) != 1:
        raise ValueError('Clock or sample count differs')
    for name in device.FOCUS:
        if len({rows[name][:2] for _, rows in runs}) != 1:
            raise ValueError('Addresses changed for ' + name)
        for header, rows in runs:
            print(name, header[0], *rows[name])
