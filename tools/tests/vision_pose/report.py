# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check matching native and firmware pose runs. Times are in microseconds."""
import argparse
from collections import defaultdict
import math
from pathlib import Path


def check(value, message):
    if not value:
        raise ValueError(message)


def parse(path, native, trace, runs):
    rows = defaultdict(list)
    boxes = []
    lines = path.read_text(errors="replace").splitlines()
    check(lines.count("POSE_PASS") == 1, f"incomplete {path}")
    check(any(line.startswith("TRACE ") for line in lines) == (trace and not native), "unexpected trace mode")
    if native:
        check(any(line.startswith(f"BEGIN pose trace={int(trace)} ") and line.endswith(f" runs={runs}")
                  for line in lines), "missing native configuration")
    else:
        check(lines.count("CAPACITY_PASS") == 1, "missing preflight failure case")
        check(any(line.startswith("RECOVERY ") for line in lines), "missing callback recovery")
    stages = defaultdict(list)
    for line in lines:
        if line.startswith("BOX "):
            data = line.split()[1:]
            check(len(data) == 41, line)
            boxes.append([float(v) for v in data])
        if line.startswith("TRACE "):
            serviced, vm, inference, stack, vm_stack, *times = map(int, line.split()[1:])
            check(serviced in (0, 1) and {vm, inference} <= {0, 1}, line)
            stages[serviced].append((vm, inference, stack, vm_stack, *times))
            check((vm != inference) == bool(serviced) and stack > 0 and vm_stack > 0 and len(times) == 7, line)
        if not line.startswith("POSE "):
            continue
        _, case, mode, *values = line.split()
        index, count, elapsed, *stats = map(int, values)
        row = rows[int(case), mode]
        check(index == len(row) - 1 and count == {5: 0, 1: 1, 3: 3}[int(case)] and elapsed > 0, line)
        if native:
            check(len(stats) == (5 if trace else 0), line)
            if trace:
                check(all(v > 0 for v in stats[:3]), line)
                check(all((v > 0) == (mode == "1") for v in stats[3:]), line)
        else:
            calls, busy, *gaps = stats
            check((calls == 0) == (mode == "sync") and len(gaps) == max(0, calls - 1), line)
            check(0 <= busy <= elapsed, line)
        row.append((elapsed, stats))
    if trace and not native:
        for serviced in (0, 1):
            group = stages[serviced]
            check(len(group) >= 3 * (runs + 1) * (1 + serviced), "missing stage timings")
            print("TRACE", serviced, "cores", sorted({r[:2] for r in group}),
                  "min stack", min(r[2] for r in group), min(r[3] for r in group))
    modes = ("0", "1") if native else ("sync", "empty", "work")
    check(set(rows) == {(n, m) for m in modes for n in (1, 3, 5)}, "missing or extra series")
    check([r[0] for r in boxes] == [1, 3, 3, 3], "unexpected result order")
    for key, series in rows.items():
        check(len(series) == runs + 1, f"unexpected run count for {key}")
    return rows, boxes


def quantiles(xs):
    s = sorted(xs)
    return "/".join(str(s[math.ceil(len(s) * p) - 1]) for p in (0.5, 0.95))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("native", type=Path)
    parser.add_argument("firmware", type=Path)
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--trace", action="store_true")
    args = parser.parse_args()
    native, reference = parse(args.native, True, args.trace, args.runs)
    firmware, actual = parse(args.firmware, False, args.trace, args.runs)
    for a, b in zip(reference, actual):
        # MicroPython prints a shorter decimal representation of the score.
        check(a[:5] == b[:5] and math.isclose(a[5], b[5], rel_tol=1e-5) and a[6:] == b[6:], (a, b))
    for name, groups in (("Libs", native), ("Python", firmware)):
        for (case, mode), records in groups.items():
            elapsed = [r[0] for r in records[1:]]
            detail = ""
            if name == "Python":
                gaps = [gap for _, values in records[1:] for gap in values[2:]]
                if gaps:
                    detail = "gap=" + quantiles(gaps)
            elif args.trace:
                detail = "stages=" + ",".join(quantiles([r[1][i] for r in records[1:]]) for i in range(3))
            rate = len(elapsed) * 1e6 / sum(elapsed)
            print(name, case, mode, quantiles(elapsed), f"{rate:.2f}/s", detail)


if __name__ == "__main__":
    main()
