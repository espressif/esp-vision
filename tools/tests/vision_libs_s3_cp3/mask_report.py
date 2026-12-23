# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Verify in-place gray mask cases against C, CP3 counters and a scalar host implementation."""

import argparse
import csv
from hashlib import sha256
from pathlib import Path

from production_report import capture, check, require, rows

WIDTH, HEIGHT = 160, 48
STRIPES = [(s, 0) for s in (1, 8, 15, 16, 32, 80)] + [(16, 1)]
OPERATIONS = ('median', 'erode', 'dilate', 'open', 'close', 'top_hat', 'black_hat')


def reference(name, span, shift):
    source = bytes((37 * i + 53) & 255 for i in range(WIDTH * HEIGHT))
    columns = [x for x in range(WIDTH) if (x - shift) // span % 2]

    def apply(data, op):
        output = bytearray(data)
        for y in range(HEIGHT):
            lines = (max(0, y - 1) * WIDTH, y * WIDTH, min(HEIGHT - 1, y + 1) * WIDTH)
            for x in columns:
                i = y * WIDTH + x
                coords = (max(0, x - 1), x, min(WIDTH - 1, x + 1))
                window = [data[row + col] for row in lines for col in coords]
                if op == 'median':
                    output[i] = sorted(window)[3] & 0xfc
                elif op == 'erode' and window.count(0) >= 5:
                    output[i] = 0
                elif op == 'dilate' and window.count(0) <= 4:
                    output[i] = 255
        return output

    if name in ('median', 'erode', 'dilate'):
        return apply(source, name)
    first, second = ('erode', 'dilate') if name in ('open', 'top_hat') else ('dilate', 'erode')
    result = apply(apply(source, first), second)
    if name.endswith('_hat'):
        for y in range(HEIGHT):
            for x in columns:
                i = y * WIDTH + x
                result[i] = abs(source[i] - result[i])
    return result


def checksum(data):
    value = 2166136261
    for byte in data:
        value = ((value ^ byte) * 16777619) & 0xffffffff
    return f'{value:08x}'


def verify(args, build, reference_hashes):
    mode = 'MA' if build == 'MA' else 'DM'
    lines = capture(args, build, 'N' + build, mode)
    arms = 1 if mode == 'MA' else 2
    expected = {(name, span, shift, arm) for name in OPERATIONS for span, shift in STRIPES for arm in range(arms)}
    calls = {(16, 0): 192, (32, 0): 96, (80, 0): 48}
    indexed = {}
    for row in rows(lines, 'S3_MASK', len(expected)):
        name = row['name']
        span, shift, arm = (int(row[k]) for k in ('span', 'shift', 'arm'))
        key = (name, span, shift, arm)
        expected.remove(key)
        passes = 1 if name in OPERATIONS[:3] else 2
        hits = arm * passes * calls.get((span, shift), 0) * 30
        mask = {'median': 1 << 17, 'erode': 1 << 15, 'dilate': 1 << 16}.get(name, 3 << 15)
        workspace = 640 if name.endswith('_hat') else 480 if passes == 2 else 320
        check(row, n=30, w=WIDTH, h=HEIGHT, exact=1, guard=1, dispatch=1, status=0,
              hits=hits, mask=mask if hits else 0, blocks=passes * 192 * 30 if hits else 0,
              hash=reference_hashes[key[:3]][0], wi=0, wp=workspace)
        require(int(row['stack_free']) > 0 and 0 < int(row['p50']) <= int(row['p95']), row)
        indexed[key] = row
    require(not expected, expected)
    return indexed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('runs', 'builds', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--before', help='Optional earlier diagnostic build, e.g. DM0')
    parser.add_argument('--after', default='DM')
    args = parser.parse_args()
    args.receipts = []
    hashes = {}
    for name in OPERATIONS:
        for span, shift in STRIPES:
            data = reference(name, span, shift)
            hashes[name, span, shift] = checksum(data), sha256(data).hexdigest()
    groups = [('a', verify(args, 'MA', hashes), 0)]
    if args.before:
        before = verify(args, args.before, hashes)
        groups.extend([('old_c', before, 0), ('old', before, 1)])
    after = verify(args, args.after, hashes)
    groups.extend([('new_c', after, 0), ('new', after, 1)])
    summary, raw = [], []
    for key, (fnv, digest) in hashes.items():
        name, span, shift = key
        result = dict(name=name, span=span, shift=shift, hash=fnv, sha256=digest)
        for label, index, arm in groups:
            row = index[key + (arm,)]
            raw.append(dict(group=label, **row))
            for stat in ('p50', 'p95'):
                result[label + '_' + stat] = int(row[stat])
        for field in ('hits', 'mask', 'blocks', 'wp'):
            result[field] = row[field]
        for stat in ('p50', 'p95'):
            value = result['new_' + stat]
            for base in ('a', 'old') if args.before else ('a',):
                baseline = result[base + '_' + stat]
                result['gain_vs_' + base + '_' + stat] = round(100 * (baseline - value) / baseline, 3)
        summary.append(result)
        if span == 1 or min(result['gain_vs_a_p50'], result['gain_vs_a_p95']) < -5:
            print(name, span, shift, *(result[label + '_p50'] for label, _, _ in groups),
                  result['gain_vs_a_p50'], result['gain_vs_a_p95'])
    args.output.mkdir(parents=True, exist_ok=True)
    for title, data in [('masked', summary), ('masked_raw', raw), ('masked_receipts', args.receipts)]:
        with (args.output / (title + '.csv')).open('w', newline='') as f:
            writer = csv.DictWriter(f, fieldnames=data[0])
            writer.writeheader()
            writer.writerows(data)
    print('Validated', len(raw), 'measurements against', len(hashes), 'host references.')


if __name__ == '__main__':
    main()
