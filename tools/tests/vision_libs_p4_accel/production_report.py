# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Validate a P4X-EYE production series and emit a CSV on stdout."""

import argparse
import csv
import hashlib
import json
import statistics
import sys
from pathlib import Path


ROUNDS = ('A1', 'B1', 'B2', 'A2')
# Diagnostic mask and successful inner calls per invocation, in test order.
PATHS = {
    'gray.fill.320x240.small': (1, 48),
    'rgb.fill.320x240.small': (1, 48),
    'gray.fill.320x240.full': (1, 240),
    'rgb.fill.320x240.full': (1, 240),
    'rgb.draw.320x240.full': (1, 240),
    'rgb.vflip.320x240.full': (2, 1),
    'rgb.draw.320x240.roi': (1, 232),
    'rgb.draw.320x240.src2': (1, 240),
    'rgb.fill.320x240.strip': (1, 240),
    'rgb.fill.320x240.dst2': (1, 1),
    'rgb.fill.480x480.full': (2, 1),
    'rgb.draw.480x480.full': (2, 1),
    'rgb.draw.480x480.roi': (2, 1),
    'rgb.vflip.480x480.full': (2, 1),
    'rgb.vflip.480x480.dst2': (0, 0),
    'gray.fill.640x480.full': (1, 480),
    'gray.fill.640x480.dst2': (1, 1),
    'gray.fill.640x576.roi': (2, 1),
    'gray.fill.640x640.full': (2, 1),
}


FILL_CONTROLS = {
    'gray.fill.320x240.small': (1, 48),
    'rgb.fill.320x240.small': (1, 48),
    'gray.fill.320x240.short2': (0, 0),
    'rgb.fill.320x240.short2': (0, 0),
    'rgb.fill.320x240.dst2': (1, 1),
    'gray.fill.640x480.dst2': (1, 1),
    'rgb.fill.480x480.dst2': (1, 1),
    'gray.fill.640x640.dst2': (1, 1),
    'gray.fill.63x48.dst2': (0, 0),
    'gray.fill.64x48.dst2': (1, 1),
    'rgb.fill.31x48.dst2': (0, 0),
    'rgb.fill.32x48.dst2': (1, 1),
}


def require(condition, label):
    if not condition:
        raise ValueError(label)


def firmware(directory):
    config = {s for s in (directory / 'sdkconfig').read_text().splitlines() if s.startswith('CONFIG_')}
    digest = hashlib.sha256((directory / 'esp-vision.elf').read_bytes()).digest()
    require((directory / 'esp-vision.bin').read_bytes()[176:208] == digest, directory)
    return config, digest.hex()


def p95(values):
    return sorted(values)[(95 * len(values) - 1) // 100]


def read_round(root, tag, elf=None, paths=PATHS):
    info = json.loads((root / (tag + '-id.json')).read_text())['result']
    require(info['identity']['board'] == 'ESP32_P4X_EYE' and info['runtime']['state'] == 'ready', tag)
    receipt = json.loads((root / (tag + '.json')).read_text())
    require(receipt['ok'] and receipt['result']['ok'] and not receipt['result']['outputTruncated'], tag)
    with (root / (tag + '.ndjson')).open() as f:
        lines = ''.join(e['data'] for e in map(json.loads, f) if e['event'] == 'python.output').splitlines()
    if elf:
        require(lines.pop(0) == 'PRODELF ' + elf, tag + ' ELF')
    elif lines[0].startswith('PRODELF '):
        lines.pop(0)
    count = len(paths)
    require(len(lines) == count + 2, tag)
    require(lines[0].startswith(f'PRODBEGIN 400000000 {count} ') and lines[-1].startswith(f'PRODEND {count} '), tag)
    records = {}
    arms = [None] if elf else [0, 1]
    for i, (name, (mask, hits)) in enumerate(paths.items()):
        label = tag + ' ' + name
        line = lines[i + 1]
        require(line.startswith('PROD '), label)
        row = json.loads(line[5:])
        n = 100 if paths is FILL_CONTROLS or i < 6 else 30
        require(row['name'] == name and row['n'] == n and row['arms'] == arms, label)
        require(row['status'] == 'pass' and all(row[k] == [True] * len(arms)
                                                for k in ('input_ok', 'exact', 'guard')), label)
        if elf:
            values = row['samples_us']
            require(len(values) == n and all(type(v) is int and v > 0 for v in values), label)
            require(row['p50'] == [statistics.median_low(values)] and row['p95'] == [p95(values)], label)
        else:
            require(row['masks'] == [[0, 0], [mask, mask]] and row['hits'] == [[0, 0], [hits, hits]], label)
        records[name] = row
    return info['identity']['deviceId'], records


def compare(root, fill_controls=False):
    paths = FILL_CONTROLS if fill_controls else PATHS
    suffix = '-check' if fill_controls else ''
    a, ah = firmware(root / 'pyA')
    b, bh = firmware(root / 'pyB')
    flags = {'CONFIG_ESP_VISION_LIBS_' + f + '=y' for f in ('PPA_FILL', 'PPA_BLEND', 'PPA_SRM')}
    require(ah != bh and a.isdisjoint(flags) and a | flags == b and
            {'CONFIG_ESP_VISION_LIBS_RGB565_PIE=y', 'CONFIG_ESP_VISION_LIBS_DRAW_FILL_PIE=y'} <= a,
            'unexpected firmware configuration')
    device, reference = read_round(root, 'D-check' if fill_controls else 'D-bench', paths=paths)
    data = {}
    for tag in ROUNDS:
        other, data[tag] = read_round(root, tag + suffix, ah if tag.startswith('A') else bh, paths)
        require(device == other, tag + ' device')
    for name, (mask, hits) in paths.items():
        ref = reference[name]
        result = dict(name=name, sha=ref['sha'], n=ref['n'], diag_mask=mask, diag_hits=hits)
        for tag in ROUNDS:
            require(all(data[tag][name][k] == ref[k] for k in ('sha', 'bytes', 'src_roi', 'dst_roi')), tag + name)
        for key, metric in [('p50', statistics.median), ('p95', p95)]:
            pooled = {}
            for arm in 'AB':
                x, y = (data[arm + i][name]['samples_us'] for i in '12')
                u, v = metric(x), metric(y)
                result[arm + '1_' + key] = u
                result[arm + '2_' + key] = v
                result[arm + '_drift_' + key + '_pct'] = round(100 * abs(u - v) / min(u, v), 2)
                pooled[arm] = metric(x + y)
                result[arm + '_' + key] = pooled[arm]
            result[key + '_reduction_pct'] = round(100 * (1 - pooled['B'] / pooled['A']), 2)
        yield result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('results', type=Path)
    parser.add_argument('--fill-controls', action='store_true')
    args = parser.parse_args()
    rows = list(compare(args.results, args.fill_controls))
    writer = csv.DictWriter(sys.stdout, fieldnames=rows[0].keys())
    writer.writeheader()
    writer.writerows(rows)
