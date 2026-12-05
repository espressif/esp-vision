#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Validate a native vision test console log and emit JUnit for target acceptance."""
import argparse
import re
from pathlib import Path
from xml.etree import ElementTree as ET


def validate(log, cases):
    lines = log.splitlines()
    results = {case: [] for case in cases}
    actual = []
    end = []
    for index, line in enumerate(lines):
        if line == "NATIVE_LIBS_END":
            end.append(index)
        match = re.fullmatch(r"NATIVE_LIBS_RESULT (\w+) (PASS|FAIL)", line)
        if match:
            case, status = match.groups()
            actual.append((index, case))
            if case in results:
                results[case].append(status)
    errors = {}
    suite_error = len(end) != 1 or any(i >= end[0] for i, _ in actual) or any(case not in results for _, case in actual)
    if suite_error:
        errors["console"] = "Expected one end marker after the expected case results."
    for case, statuses in results.items():
        if statuses != ["PASS"]:
            errors[case] = f"Expected one PASS, received {statuses}."
    return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--cases", nargs="+", required=True)
    parser.add_argument("--junit", type=Path, required=True)
    args = parser.parse_args()
    if len(set(args.cases)) != len(args.cases):
        parser.error("duplicate case requested")
    errors = validate(args.log.read_text(errors="replace"), args.cases)
    cases = args.cases + (["console"] if "console" in errors else [])
    suite = ET.Element("testsuite", name="native_vision", tests=str(len(cases)), failures=str(len(errors)))
    for name in cases:
        test = ET.SubElement(suite, "testcase", classname="native_vision", name=name)
        if name in errors:
            ET.SubElement(test, "failure", message=errors[name])
    ET.ElementTree(suite).write(args.junit, encoding="utf-8", xml_declaration=True)
    return int(bool(errors))


if __name__ == "__main__":
    raise SystemExit(main())
