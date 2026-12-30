# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Compare an S3 trial image with two candidate boots and an optional source-offset probe."""

import argparse
import csv
from pathlib import Path

from production_report import KEY, capture, check, require, rows, validate_cases


def change(before, after):
    return round(100 * (1 - after / before), 3)


def compare(args, tables):
    first, last = args.candidate_runs
    config = (args.builds / args.candidate / 'sdkconfig').read_bytes()
    require(config == (args.builds / args.trial / 'sdkconfig').read_bytes(), 'candidate sdkconfig mismatch')
    groups = []
    for run, build in ((first, args.candidate), (last, args.candidate), ('N' + args.trial, args.trial)):
        lines = capture(args, build, run, 'B')
        groups.extend(validate_cases(lines, False, tables, run))
    for tag in ('jpeg', 'decode'):
        require(len({r['hash'] for r in tables[tag]}) == 1, tag)
    results = []
    for a, b, trial in zip(*groups):
        result = {k: trial[k] for k in KEY + ['hash', 'wi', 'wp']}
        check(a, **result)
        check(b, **result)
        for q in ('p50', 'p95'):
            before = (int(a[q]) + int(b[q])) / 2
            after = int(trial[q])
            result['first_' + q] = a[q]
            result['last_' + q] = b[q]
            result['before_' + q] = before
            result['trial_' + q] = after
            result['gain_' + q] = change(before, after)
        result['review'] = int(min(result['gain_p50'], result['gain_p95']) < -5)
        if result['review']:
            print('REVIEW', *(result[k] for k in ('name', 'w', 'offset', 'gain_p50', 'gain_p95')))
        results.append(result)
    tables['comparison'] = results
    print(f'Validated {len(results)} cases with matching hashes. Worst P50 and P95 gains (%)',
          min(r['gain_p50'] for r in results), min(r['gain_p95'] for r in results))


def gray_probe(args, tables):
    addresses, groups = set(), {}
    for idx, build in enumerate(args.gray):
        lines = capture(args, build, 'N' + build, 'GA' if idx == 0 else 'GB')
        data = rows(lines, 'S3_GRAY', 3)
        require({r['name'] for r in data} == {'convert', 'resize', 'transform'}, build)
        for r in data:
            check(r, w=160, h=48, n=300, hits=0, status=0, exact=1, guard=1)
            require(0 < int(r['p50']) <= int(r['p95']) and int(r['stack_free']) > 0, r)
            src, dst = int(r['src'], 16), int(r['dst'], 16)
            require(src % 64 == 2 and dst % 64 == 0, r)
            addresses.add((src, dst))
            groups.setdefault(r['name'], []).append(r)
            tables.setdefault('gray', []).append(dict(build=build, **r))
    require(len(addresses) == 1, ('unequal addresses', addresses))
    require(len({r['hash'] for r in tables['gray']}) == 1, 'gray output hash')
    if 'comparison' in tables:
        for r in tables['comparison']:
            if r['name'].endswith('.gray.rgb'):
                check(r, hash=tables['gray'][0]['hash'])
    for name, (baseline, old, new) in groups.items():
        print(name, 'P50 A/old/new (us)', baseline['p50'], old['p50'], new['p50'],
              'P95 A/old/new (us)', baseline['p95'], old['p95'], new['p95'],
              'P50/P95 gains vs old (%)', *(change(int(old[q]), int(new[q])) for q in ('p50', 'p95')))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('runs', 'builds', 'output'):
        parser.add_argument('--' + option, type=Path, required=True)
    parser.add_argument('--candidate', default='B')
    parser.add_argument('--candidate-runs', nargs=2, default=['NB1', 'NB2'])
    parser.add_argument('--trial', help='Additional candidate, with console log N<name>.log')
    parser.add_argument('--gray', nargs=3, metavar=('BASE', 'OLD', 'NEW'))
    args = parser.parse_args()
    require(args.trial or args.gray, 'Specify --trial or --gray')
    args.receipts = []
    tables = {}
    if args.trial:
        compare(args, tables)
    if args.gray:
        gray_probe(args, tables)
    tables['receipts'] = args.receipts
    args.output.mkdir(parents=True, exist_ok=True)
    for name, data in tables.items():
        with (args.output / ('candidate_' + name + '.csv')).open('w', newline='') as f:
            writer = csv.DictWriter(f, fieldnames=data[0])
            writer.writeheader()
            writer.writerows(data)


if __name__ == '__main__':
    main()
