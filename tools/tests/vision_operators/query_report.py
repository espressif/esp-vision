# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Report query cycles per call grouped by batch and tick boundary."""
from pathlib import Path
from statistics import median
import sys

NAMES = ('image_buffer_as_view', 'image_canny_workspace', 'image_rgb565_mean3_workspace', 'match_template_workspace')


def report(path):
    lines = path.read_text(errors='replace').splitlines()
    data = [line.split() for line in lines if line.startswith('QUERY ')]
    if lines.count('OP_PASS') != 1 or len(data) != 1200 or any(line.startswith('OP_FAIL') for line in lines):
        raise ValueError('Incomplete query log')
    rows = iter(data)
    for name in NAMES:
        for batch in (16, 64, 256):
            groups = [[], []]
            for i in range(100):
                _, op, count, seq, cycles, ticks = next(rows)
                if (op, int(count), int(seq)) != (name, batch, i) or int(cycles) < 1 or int(ticks) < 0:
                    raise ValueError(f'Invalid record for {name} {batch} {i}')
                groups[int(ticks) > 0].append(int(cycles) / batch)
            for tick, samples in enumerate(groups):
                if samples:
                    n = len(samples)
                    print(name, batch, tick, n, median(samples), sorted(samples)[(95 * n - 1) // 100])


if __name__ == '__main__':
    report(Path(sys.argv[1]))
