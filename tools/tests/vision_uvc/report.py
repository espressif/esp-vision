# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check two stream lifetimes and summarize device-side timing only."""
import argparse
from pathlib import Path


def report(path):
    lines = path.read_text(errors='replace').splitlines()
    stats = [list(map(int, line.split()[1:])) for line in lines if line.startswith('UVC_STATS ')]
    calls = [list(map(int, line.split()[1:])) for line in lines if line.startswith('UVC_CALLS ')]
    if lines.count('UVC_PASS') != 1 or len(stats) != 4 or len(calls) != 2:
        raise ValueError('expected one complete traced run')
    # The fourth snapshot follows the unconditional reset in finally.
    # No stream is open there, so teardown must be idempotent.
    if stats[3] != stats[2]:
        raise ValueError('unexpected activity or retained storage after final reset')
    for i, label in enumerate(('write', 'preview')):
        mode, w, h, size, count, written, elapsed, maximum = calls[i]
        if mode != i or min(w, h, size, count) <= 0:
            raise ValueError(f'invalid {label} fixture')
        before, after = stats[i:i+2]
        if len(before) != 16 or len(after) != 16 or any(before[-2:] + after[-2:]):
            raise ValueError(f'{label} left an active transfer or retained frame storage')
        delta = [b - a for a, b in zip(before[:14], after[:14])]
        (accepted, busy, retries, wait, submit, copy, starts, rejected, send, releases,
         held, cancelled, closed, freed) = delta
        if (min(delta) < 0 or starts != releases or not min(starts, accepted, closed, freed)
                or accepted + busy != count or (not i and accepted != written)):
            raise ValueError(f'{label} publication or lifetime mismatch {delta} {calls[i]}')
        print(label, dict(calls=count, accepted=accepted, busy=busy, retries=retries,
                          transfers=starts, rejected=rejected, cancellations=cancelled, freed=freed))
        print('us', dict(call=elapsed/count, max_call=maximum, submit=submit/count, wait=wait/count,
                         copy=copy/accepted, send=send/(starts+rejected), hold=held/releases))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    report(parser.parse_args().log)
