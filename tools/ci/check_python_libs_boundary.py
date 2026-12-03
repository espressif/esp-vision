# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check compiled MicroPython bindings against the Libs public headers and symbols."""

import argparse
import json
from pathlib import Path
import re
import subprocess


ROOT = Path(__file__).resolve().parents[2]
PRIVATE = ROOT / "components/esp_vision_libs/src"
MODULES = ROOT / "modules"
PUBLIC_SYMBOLS = ROOT / "tools/tests/vision_libs/public_symbols.txt"


def binding_objects(database):
    for entry in json.loads(database.read_text()):
        directory = Path(entry["directory"])
        source = (directory / entry["file"]).resolve()
        if source.is_relative_to(MODULES):
            yield source, (directory / entry["output"]).resolve()


def dependencies(build, objects):
    targets = [str(obj.relative_to(build)) for _, obj in objects]
    output = subprocess.check_output(["ninja", "-t", "deps", *targets], cwd=build, text=True)
    current = None
    result = {}
    for line in output.splitlines():
        if line.startswith("    ") and current is not None:
            result[current].append((build / line.strip()).resolve())
        elif line:
            name, separator, status = line.partition(": #deps ")
            current = (build / name).resolve() if separator and status.endswith("(VALID)") else None
            if current is not None:
                result[current] = []
        else:
            current = None
    return result


def check(database):
    build = database.parent
    public_symbols = set(PUBLIC_SYMBOLS.read_text().splitlines())
    cache = (build / "CMakeCache.txt").read_text()
    nm = re.search(r"^CMAKE_NM:[^=]*=(.+)$", cache, re.MULTILINE).group(1)
    objects = sorted(set(binding_objects(database)))
    if not objects:
        raise ValueError("No MicroPython binding compile entries")
    deps = dependencies(build, objects)
    violations = []
    for source, obj in objects:
        if not obj.is_file() or not deps.get(obj):
            violations.append(f"{source.name}: missing object or compiler dependencies for {obj.name}")
            continue
        for header in deps[obj]:
            if header.is_relative_to(PRIVATE):
                violations.append(f"{source.name}: {header.relative_to(ROOT)}")
        symbols = subprocess.check_output(
            [nm, "--undefined-only", "--demangle", "--format=posix", str(obj)], text=True
        )
        for symbol in re.findall(r"^((?:evl_|esp_vision_libs_)\w+)", symbols, re.MULTILINE):
            if symbol not in public_symbols:
                violations.append(f"{source.name}: non-public Libs symbol {symbol}")
    return len(objects), sorted(set(violations))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compile_commands", type=Path)
    args = parser.parse_args()
    count, violations = check(args.compile_commands.resolve())
    if violations:
        raise SystemExit("\n".join(violations))
    print(f"Checked Libs dependencies and undefined symbols in {count} MicroPython binding objects")


if __name__ == "__main__":
    main()
