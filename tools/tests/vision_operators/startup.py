# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Inspect every captured reset, including panics before app_main."""
import argparse
import json
from pathlib import Path
import re

RESET = re.compile(r'^rst:(0x[0-9a-fA-F]+)\s*\(([^)]+)\)', re.M)
PANIC = re.compile(r'Guru Meditation|access fault|panic.ed|abort\(\) was called|Brownout|watchdog triggered', re.I)


def inspect(text):
    resets = list(RESET.finditer(text))
    if not resets or PANIC.search(text[:resets[0].start()]):
        raise ValueError('Missing reset header or crash before first header')
    for i, reset in enumerate(resets):
        part = text[reset.start():resets[i + 1].start() if i + 1 < len(resets) else None]
        entry = part.find('Calling app_main()')
        fault = PANIC.search(part)
        state = 'entered' if entry >= 0 else 'no_entry_record'
        if fault:
            state = 'fault_after_entry' if 0 <= entry < fault.start() else 'fault_without_prior_entry'
        regs = dict(re.findall(r'\b(MEPC|MCAUSE|MTVAL|RA|SP)\s*:\s*(0x[0-9a-fA-F]+)', part))
        yield dict(reason=reset[2], code=reset[1], state=state, registers=regs,
                   store_fault='Store access fault' in part, line=text.count('\n', 0, reset.start()) + 1)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', nargs='+', type=Path)
    failed = False
    for path in parser.parse_args().logs:
        try:
            events = list(inspect(path.read_text(errors='replace')))
        except ValueError as exc:
            print(json.dumps(dict(file=str(path), error=str(exc))))
            failed = True
            continue
        for event in events:
            print(json.dumps(dict(file=str(path), **event)))
            failed |= event['state'] != 'entered'
    raise SystemExit(int(failed))
