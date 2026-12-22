# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Collect validated S3 camera phase timings and post-GC heap checkpoints."""

import argparse
import csv
from pathlib import Path
import sys

from report import check, payload, receipt, stress


def summarize(root):
    device = None
    for mode in ('soak', 'cam'):
        for arm in ('D', 'A1', 'B2'):
            tag = arm + '-' + mode
            serial, points = stress(root, tag)
            if device is None:
                device = serial
            check(serial == device, tag + ' different device')
            _, lines = receipt(root, tag)
            elapsed = (payload(lines[-1], 'S3SOAKEND')['elapsed_ms'] if mode == 'soak'
                       else int(lines[-1].split()[-1]))
            check(elapsed > 0, tag + ' time')
            for point in points:
                at, heaps = point['at'], point['heaps']
                row = dict(tag=tag, elapsed_ms=elapsed, at=at, gc_free=point['free'],
                           idf_free=sum(h[1] for h in heaps), idf_largest=max(h[2] for h in heaps),
                           idf_low_water_sum=sum(h[3] for h in heaps))
                if mode == 'soak':
                    yield dict(row, phase='checkpoint', n=at, op='', p50='', p95='', maximum='')
                    continue
                for line in lines[4 * at + 1:4 * at + 4]:
                    phase = payload(line, 'S3CAM')
                    for op, (p50, p95, maximum) in phase['stats'].items():
                        yield dict(row, phase=phase['phase'], n=phase['n'], op=op,
                                   p50=p50, p95=p95, maximum=maximum)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    args = parser.parse_args()
    data = list(summarize(args.root))
    writer = csv.DictWriter(sys.stdout, fieldnames=data[0].keys())
    writer.writeheader()
    writer.writerows(data)
