# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Verify matching QVGA JPEG stress runs and report allocation and latency distributions."""

import argparse
import csv
import hashlib
import json
from pathlib import Path
from statistics import median
import sys

from device import seed
from report import check, firmware, p95, payload, receipt

PHASES = (('encode', True, 0), ('encode', False, 0), ('gray', True, 0), ('rgb', True, 0),
          ('gray', True, 16), ('rgb', True, 16), ('small', True, 0), ('small', False, 0))


def summarize(root, tags):
    baseline = None
    for tag in tags:
        device, lines = receipt(root, tag)
        check(len(lines) == len(PHASES) + 2, tag + ' count')
        header = payload(lines[0], 'S3JBEGIN')
        elf, _ = firmware(root, tag[0])
        diag, n = tag.startswith('D'), header['n']
        check(elf == header['elf'] and header['freq'] == 240000000 and header['diagnostic'] == diag, tag + ' ELF')
        check(header['rejected'] == 2 and 30 <= n <= 128 and 1200 < header['jpg_bytes'] < 76800, tag + ' preflight')
        check(len(header['sha']) == 5 and all(len(bytes.fromhex(s)) == 32 for s in header['sha']) and
              header['sha'][0] == hashlib.sha256(seed(320 * 240 * 2)).hexdigest(), tag + ' source')
        signature = (device, n, header['sha'], header['jpg_bytes'], header['threshold'])
        if baseline is None:
            baseline = signature
        check(signature == baseline, tag + ' changed device, GC, inputs or outputs')
        end = lines[-1].split()
        check(end[:3] == ['S3JEND', str(len(PHASES)), str(n)] and 0 < int(end[3]) <= header['budget'],
              tag + ' end')
        for line, (op, copy, every) in zip(lines[1:-1], PHASES):
            row = payload(line, 'S3J')
            name = tag + ' ' + op
            check((row['op'], row['copy'], row['every']) == (op, copy, every), name + ' phase')
            check(row['checked'] == row['n'] == n and row['hits'] == (0 if diag else None), name + ' count')
            check(row['sha'] == header['sha'][{'encode': 1, 'gray': 2, 'rgb': 3, 'small': 4}[op]], name + ' bytes')
            for key in ('prep', 'manual', 'us', 'delta'):
                check(len(row[key]) == n and all(type(v) is int for v in row[key]), name + ' ' + key)
            check([i for i, t in enumerate(row['manual']) if t] == (list(range(16, n, 16)) if every else []),
                  name + ' collection schedule')
            path = [a + b + c for a, b, c in zip(row['prep'], row['manual'], row['us'])]
            check(all(x > 0 for x in row['us']) and row['loop'] >= sum(path) and row['drain'] > 0, name + ' times')
            result = dict(tag=tag, op=op, copy=copy, manual_every=every, n=n, jpeg_bytes=header['jpg_bytes'])
            for key, series in (('call', row['us']), ('path', path)):
                result[key + '_p50'] = median(series)
                result[key + '_p95'] = p95(series)
                result[key + '_p99'] = sorted(series)[(99 * n - 1) // 100]
                result[key + '_max'] = max(series)
                result[key + '_ge50ms'] = sum(us >= 50000 for us in series)
            result.update(free_jumps=sum(delta > 0 for delta in row['delta']),
                          ge50ms_with_jump=sum(us >= 50000 and delta > 0 for us, delta in zip(row['us'], row['delta'])),
                          prep_sum=sum(row['prep']), manual_sum=sum(row['manual']), drain=row['drain'],
                          path_drain=sum(path) + row['drain'], observed_drain=row['loop'] + row['drain'],
                          free=json.dumps(row['free']), stack=json.dumps([r[2:4] for r in row['memory']]),
                          idf_free=json.dumps([sum(x[1] for x in r[4]) for r in row['memory']]),
                          idf_largest=json.dumps([max(x[2] for x in r[4]) for r in row['memory']]))
            yield result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('tags', nargs='+')
    args = parser.parse_args()
    data = list(summarize(args.root, args.tags))
    writer = csv.DictWriter(sys.stdout, fieldnames=data[0].keys())
    writer.writeheader()
    writer.writerows(data)
