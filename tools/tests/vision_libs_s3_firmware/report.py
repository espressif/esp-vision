# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Verify S3-EYE and S3 DevKitC UVC CLI receipts, CP3 counts, scalar reference pixels and timings."""

import argparse
import csv
import hashlib
import json
from functools import lru_cache
from pathlib import Path
from statistics import median, median_low
import sys

from device import cases, label
from reference import signature

ROUNDS = ('A1', 'B1', 'B2', 'A2')
FLAGS = {'CONFIG_ESP_VISION_LIBS_S3_' + feature + '_PIE=y'
         for feature in ('BITWISE', 'MEDIAN', 'MORPHOLOGY', 'PIXEL')}
INVERT = 'CONFIG_ESP_VISION_LIBS_S3_INVERT_PIE=y'


def check(value, error):
    if not value:
        raise ValueError(error)


def p95(values):
    return sorted(values)[(95 * len(values) - 1) // 100]


@lru_cache(maxsize=3)
def firmware(root, arm):
    folder = root / arm
    config = {line for line in (folder / 'sdkconfig').read_text().splitlines() if line.startswith('CONFIG_')}
    enabled = {line for line in config if line.startswith('CONFIG_ESP_VISION_LIBS_S3_')}
    expected = {'A': set(), 'B': FLAGS, 'D': FLAGS | {INVERT}}
    if arm == 'B' and INVERT in enabled:
        expected[arm] = FLAGS | {INVERT}
    check(enabled == expected[arm], f'{arm} options {enabled}')
    sha = hashlib.sha256()
    with (folder / 'esp-vision.elf').open('rb') as elf:
        for block in iter(lambda: elf.read(1 << 20), b''):
            sha.update(block)
    with (folder / 'esp-vision.bin').open('rb') as image:
        check(image.read(208)[176:208] == sha.digest(), arm + ' ELF digest')
    return sha.hexdigest(), frozenset(config)


def receipt(root, tag):
    folder = root / 'runs'
    identity = json.loads((folder / (tag + '-id.json')).read_text())
    runtime = identity['result']['runtime']
    check(identity['ok'] and runtime['state'] == 'ready' and not runtime['scriptRunning'], tag + ' runtime')
    info = identity['result']['identity']
    check(info['board'] in ('ESP32_S3_EYE', 'ESP32_S3_DEVKITC_UVC') and info['deviceId'], tag + ' board')
    received = json.loads((folder / (tag + '.json')).read_text())
    check(received['ok'] and received['result']['ok'] and not received['result']['outputTruncated'], tag + ' receipt')
    with (folder / (tag + '.ndjson')).open() as stream:
        output = ''.join(e['data'] for e in map(json.loads, stream) if e['event'] == 'python.output')
    lines = output.splitlines()
    check(lines == (folder / (tag + '.out')).read_text().splitlines(), tag + ' transcript')
    return (info['board'], info['deviceId']), lines


def payload(line, prefix):
    check(line.startswith(prefix + ' '), prefix + ' missing')
    return json.loads(line[len(prefix) + 1:])


def measurements(root, tag, n=30, only='', invert=False):
    device, lines = receipt(root, tag)
    diag = tag.startswith('D')
    elf, config = firmware(root, tag[0])
    check(len(lines) >= 3 and lines[0] == f'S3BEGIN {elf} 240000000 {n} {int(diag)} {int(invert)}', tag + ' header')
    tests = [test for test in cases(invert) if only in label(test)]
    check(tests and len(lines) == len(tests) + 2, tag + ' case count')
    result, failures = {}, []
    for test, line in zip(tests, lines[1:-1]):
        row = payload(line, 'S3AB')
        name, expected = label(test), test[-1]
        if tag.startswith('B') and INVERT in config and test[1] in ('invert', 'negate'):
            expected = 1
        check(row.get('name') == name, tag + ' wrong case ' + name)
        try:
            check('error' not in row, row.get('error'))
            check(row['expected'] == expected, 'wrong script')
            check(row['inputs'] and row['guard'] and row['exact'], 'buffers')
            check((row['sha'], row['length']) == signature(test), 'reference pixels')
            for field in ('us', 'first', 'stats'):
                check(len(row[field]) == 1 + int(diag), field + ' arms')
            check(all(type(v) is int and v > 0 for v in row['first']), 'cold start')
            for values, stats in zip(row['us'], row['stats']):
                check(len(values) == n and all(type(v) is int and v > 0 for v in values), 'samples')
                check(stats == [median_low(values), p95(values), max(values)], 'statistics')
            if diag:
                check(row['dispatch'] and row['hits'] == [[0, 0], [expected] * 2] and
                      row['masks'] == [[0, 0], [int(expected != 0)] * 2], 'dispatch ' + str(row['hits']))
            else:
                check(row['dispatch'] is None and row['hits'] is None and row['masks'] is None, 'production counters')
        except ValueError as error:
            failures.append(f'{name} {error}')
        result[name] = row
    check(not failures, tag + ' failures\n' + '\n'.join(failures))
    end = lines[-1].split()
    check(len(end) == 5 and end[:3] == ['S3END', str(len(tests)), '0'] and
          int(end[3]) > 0 and int(end[4]) > 0, tag + ' end')
    return device, result


def stress(root, tag):
    device, lines = receipt(root, tag)
    diag = tag.startswith('D')
    elf, _ = firmware(root, tag[0])
    if tag.endswith('-soak'):
        check(len(lines) == 7 and lines[0] == f'S3SOAKBEGIN {elf} 240000000 1000 {int(diag)}', tag + ' header')
        checkpoints = [payload(line, 'S3SOAK') for line in lines[1:-1]]
        check([x['at'] for x in checkpoints] == [0, 250, 500, 750, 1000], tag + ' checkpoints')
        result = payload(lines[-1], 'S3SOAKEND')
        check(result['n'] == 1000 and result['hits'] == ([1000, 1000, 48000, 48000, 48000, 0] if diag else None),
              tag + ' hits')
        golden = {label(test): signature(test)[0] for test in cases()}
        names = ('rgb.b_xor.aligned', 'rgb.add.aligned', 'rgb.to_grayscale.out',
                 'gray.median.aligned', 'gray.erode.aligned', 'rgb.add.offset')
        check(result['sha'] == [golden[k + '.160x48'] for k in names], tag + ' pixels')
    else:
        cycles, frames = (4, 250) if diag else (3, 30)
        check(len(lines) == 4 * cycles + 2 and
              lines[0] == f'S3CAMBEGIN {elf} 240000000 {cycles} {frames} {int(diag)}', tag + ' header')
        checkpoints = []
        for cycle in range(cycles):
            for j, phase in enumerate(('before', 'stream', 'after')):
                d = payload(lines[4 * cycle + j + 1], 'S3CAM')
                n = frames if j == 1 else 3
                check((d['phase'], d['cycle'], d['n'], d['checked']) == (phase, cycle, n, n if diag else None),
                      tag + ' camera sequence')
                check(set(d['stats']) == ({'add', 'offset', 'capture', 'lcd'} if j == 1 else {'add', 'offset'}),
                      tag + ' camera methods')
                check(all(0 < a <= b <= c for a, b, c in d['stats'].values()), tag + ' camera timing')
            checkpoints.append(payload(lines[4 * cycle + 4], 'S3STOP'))
            check(checkpoints[-1]['at'] == cycle, tag + ' shutdown')
        end = lines[-1].split()
        check(len(end) == 4 and end[:3] == ['S3CAMEND', str(cycles), str(cycles * frames)] and
              int(end[3]) > 0, tag + ' end')
    for point in checkpoints:
        check(point['free'] > 0 and point['heaps'] and all(len(heap) == 4 for heap in point['heaps']),
              tag + ' heap snapshots')
    return device, checkpoints


def compare(root, n=30):
    device, diag = measurements(root, 'D', n)
    builds = {arm: firmware(root, arm) for arm in 'ABD'}
    check(len({elf for elf, _ in builds.values()}) == 3, 'identical firmware')
    options = FLAGS | ({INVERT} if INVERT in builds['B'][1] else set())
    check(builds['A'][1] | options == builds['B'][1] and builds['B'][1] | {INVERT} == builds['D'][1],
          'unexpected firmware configuration differences')
    if INVERT in options:
        serial, inversion = measurements(root, 'D-invert', 100, invert=True)
        check(device == serial, 'D-invert different device')
        diag.update(inversion)
    rounds = {}
    for tag in ROUNDS:
        serial, rounds[tag] = measurements(root, tag, n)
        check(device == serial, tag + ' different device')
    for name, row in diag.items():
        result = dict(name=name, sha=row['sha'], length=row['length'], n=n, diagnostic_n=len(row['us'][0]),
                      diagnostic_hits=row['hits'][1][0],
                      diagnostic_mask=row['masks'][1][0])
        for metric, fn in [('p50', median), ('p95', p95)]:
            a, b = map(fn, row['us'])
            result['D_C_' + metric] = a
            result['D_candidate_' + metric] = b
            result['D_' + metric + '_reduction_pct'] = round(100 * (1 - b / a), 2)
            pooled = {}
            for arm in 'AB':
                x, y = [rounds[arm + i][name]['us'][0] for i in '12']
                u, v = fn(x), fn(y)
                result[arm + '1_' + metric] = u
                result[arm + '2_' + metric] = v
                result[arm + '_drift_' + metric + '_pct'] = round(100 * abs(u - v) / min(u, v), 2)
                pooled[arm] = fn(x + y)
                result[arm + '_' + metric] = pooled[arm]
            result[metric + '_reduction_pct'] = round(100 * (1 - pooled['B'] / pooled['A']), 2)
        yield result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('--tag', help='validate just one round, diagnostic, soak or camera receipt')
    parser.add_argument('--only', default='', help='match the same substring as the device script')
    parser.add_argument('--n', type=int, default=30)
    parser.add_argument('--invert', action='store_true', help='expect diagnostic mode 3')
    args = parser.parse_args()
    if args.tag:
        if args.tag.endswith(('-cam', '-soak')):
            serial, result = stress(args.root, args.tag)
        else:
            serial, result = measurements(args.root, args.tag, args.n, args.only, args.invert)
        print(args.tag, serial[1], len(result), 'verified')
        return
    if args.invert or args.only or args.n < 30:
        parser.error('the four-round report needs the full default feature set and at least 30 samples')
    rows = list(compare(args.root, args.n))
    writer = csv.DictWriter(sys.stdout, fieldnames=rows[0].keys())
    writer.writeheader()
    writer.writerows(rows)


if __name__ == '__main__':
    main()
