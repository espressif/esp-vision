# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""List public Libs symbols and image entry points compiled for one configuration."""
import argparse
import ast
import csv
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[3]
TABLES = {'locals_dict_table': 'img', 'py_histogram_locals_dict_table': 'hist', 'globals_dict_table': 'image'}
UNAVAILABLE = 'py_func_unavailable_obj'


def bindings(source, active=False):
    result = {}
    for table, prefix in TABLES.items():
        body, = re.findall(r'\b' + table + r'\[\]\s*=\s*\{(.*?)\};', source, re.S)
        entries = re.findall(r'MP_ROM_QSTR\(MP_QSTR_(\w+)\),\s*MP_ROM_PTR\(&([\w]+)\)', body)
        if not entries or body.count('MP_ROM_PTR(') != len(entries):
            raise ValueError(f'Check registration syntax in {table}')
        for key, value in entries:
            name = prefix + '.' + key
            if active and name in result:
                raise ValueError(f'Duplicate active binding {name}. Use preprocessed input.')
            result.setdefault(name, set()).add(value)
    return result


def stubs(source):
    names = set()
    for node in ast.parse(source).body:
        if isinstance(node, ast.ClassDef) and node.name in ('Image', 'histogram'):
            prefix = 'img.' if node.name == 'Image' else 'hist.'
            names.update(prefix + item.name for item in node.body if isinstance(item, ast.FunctionDef))
        if isinstance(node, (ast.FunctionDef, ast.ClassDef)):
            names.add('image.' + node.name)
    return names


def inventory(preprocessed, archives):
    public = set((ROOT / 'tools/tests/vision_libs/public_symbols.txt').read_text().split())
    for symbols in archives:
        if not public.intersection(symbols):
            raise ValueError('No public Libs symbols found')
    for name in sorted(public):
        yield 'Libs', name, '', '', '', *(int(name in symbols) for symbols in archives)

    candidates = bindings((ROOT / 'modules/py_image.c').read_text())
    declared = stubs((ROOT / 'stubs/image.pyi').read_text())
    active = {key: next(iter(values)) for key, values in bindings(preprocessed, active=True).items()}
    for name, target in active.items():
        if target not in candidates.get(name, ()):
            raise ValueError(f'Unrecognized entry {name} -> {target}')
    for name in sorted(candidates):
        target = active.get(name)
        aliases = sorted(k for k, v in active.items() if v == target and k != name and v != UNAVAILABLE)
        yield 'Python', name, target or 'absent', ' '.join(aliases), int(name in declared), '', ''


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bindings', type=Path, help='py_image.c preprocessed with -E -fdirectives-only -P')
    parser.add_argument('archives', nargs=2, type=Path, help='nm -g --defined-only output for default and candidate')
    args = parser.parse_args()
    rows = list(inventory(args.bindings.read_text(), [set(p.read_text().split()) for p in args.archives]))
    writer = csv.writer(sys.stdout)
    writer.writerow(['entry', 'name', 'binding', 'aliases', 'stub', 'default_archive', 'candidate_archive'])
    writer.writerows(rows)
