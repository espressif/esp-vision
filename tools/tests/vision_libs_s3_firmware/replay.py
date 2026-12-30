# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Map independent UART0 markers to S3 firmware cases, including partial captures."""
import argparse
import hashlib
import json
from pathlib import Path
import re

from device import cases, label


def decode(text, digest):
    names = [label(case) for case in cases()]
    if len(names) != 138 or len(set(names)) != len(names):
        raise ValueError('Review replay order')
    phases = ('before_gc', 'before_serialize', 'after_output')
    started = False
    steps = []
    signals = []
    for line in text.splitlines():
        if line.startswith('S3PROBE '):
            if started or not line.startswith('S3PROBE elf=' + digest + ' reset='):
                raise ValueError('Wrong ELF or multiple sessions')
            started = True
        if not started:
            continue
        if line.startswith('S3MARK '):
            _, marker, cycles = line.split()
            index = int(marker)
            if index != len(steps) or index >= 3 * len(names):
                raise ValueError('Missing, duplicate or out-of-order UART records')
            steps.append(dict(name=names[index // 3], phase=phases[index % 3], cycles=int(cycles)))
        if re.search(r'panic|watchdog|wdt|rst:|guru meditation|abort\(|backtrace:|register dump', line, re.I):
            signals.append(line)
        if re.search(r'\brst:0x', line):
            break
    if not started:
        raise ValueError('Missing probe header')
    return dict(markers=len(steps), completed=len(steps) // 3, last=steps[-1] if steps else None, signals=signals)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('elf', type=Path)
    parser.add_argument('uart', type=Path)
    args = parser.parse_args()
    digest = hashlib.sha256(args.elf.read_bytes()).hexdigest()
    print(json.dumps(decode(args.uart.read_text(errors='replace'), digest), indent=2))
